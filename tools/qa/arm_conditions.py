"""Build isolated AN386 images and collect GCC masking MC/DC and branch outcomes."""
import argparse
from collections import defaultdict
import csv
import gzip
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
POST = {"qemu_ram_post_rejection", "qemu_rom_post_rejection", "qemu_march_rom_post_rejection",
        *(f"qemu_ram_post_rejection_{n}" for n in range(2, 6))}


SCHED_FAULTS = {"qemu_sched_" + case + "_reset" for case in (
    "priority", "dormant", "total", "bitmap", "count", "cursor", "tail", "sentinel",
    "link", "cycle", "previous", "owner", "container", "wronglist", "missing", "current", "impersonate")}

ACL_FAULTS = {"qemu_acl_" + case + "_reset" for case in (
    "extra", "lost", "privilege", "active", "mode", "reference",
    "update_reference", "update_pregrant", "update_grant", "update_revoke")}


def verify_assertions(calls, out):
    """GCC can fold several assertion sites within a function into one call."""
    with (ROOT / "tools/qa/freertos-guards.csv").open() as stream:
        expected = {r["test"]: r["function"] for r in csv.DictReader(stream)}
    if set(expected) != set(calls) or len(expected) != 103:
        raise ValueError(f"Unexpected assertion suite: {set(expected) ^ set(calls)}")
    images = {image for image, pc in calls.values()}
    if len(images) != 1:
        raise ValueError("Expected one assertion image")
    symbols = subprocess.check_output(
        ["arm-none-eabi-addr2line", "-f", "-e", images.pop(), *(pc for _, pc in calls.values())],
        text=True).splitlines()
    if len(symbols) != 2 * len(calls):
        raise ValueError("Incomplete assertion symbolization")
    with (out / "freertos-guards.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["test", "pc", "function", "debug_location"])
        for name, symbol, source in zip(calls, symbols[::2], symbols[1::2]):
            writer.writerow([name, calls[name][1], symbol, source])
            if symbol.split(".")[0] != expected[name]:
                raise ValueError(f"{name}: expected {expected[name]}, observed {symbol} at {source}")


def verify_vendor_gaps(totals, out):
    """Track raw misses exactly. Nothing in the review register changes coverage."""
    with (ROOT / "tools/qa/freertos-gaps.csv").open() as stream:
        records = list(csv.reader(stream))
    header, rows = records[0], records[1:]
    known = {tuple(row[:-1]) for row in rows}
    if len(known) != len(rows) or any(not row[-1] for row in rows):
        raise ValueError("Duplicate or unclassified FreeRTOS gap")
    missing = {(path, *map(str, key)) for path, results in totals.items()
               for key, hit in results.items() if not hit}
    counts = {kind: sum(key[3] == kind for results in totals.values() for key in results)
              for kind in ("branch", "mcdc")}
    if counts != {"branch": 1064, "mcdc": 1052} or missing != known:
        raise ValueError(f"Review vendor evidence: {counts}, new {sorted(missing-known)[:5]}, "
                         f"resolved {sorted(known-missing)[:5]}")
    with (out / "freertos-gaps.csv").open("w", newline="") as stream:
        csv.writer(stream).writerows([header, *rows])


def collect(build, guard_output=None, inject=False, vendor=None):
    calls = {}
    tests = json.loads(subprocess.check_output(
        ["ctest", "--test-dir", build, "--show-only=json-v1"]))["tests"]
    if inject:
        from qemu_fault import CASES, vendor_fault
        cmd = next(t["command"] for t in tests if t["name"] == "qemu_vendor_cursor")
        for case in CASES:
            tests.append({"name": f"qemu_operand_{case}", "case": case,
                          "command": [*cmd[:-1], str(Path(cmd[-1]).with_name("osr_vendor_fault.elf"))]})
    names = set()
    witnesses = []
    previous = None
    for test in tests:
        name = test["name"]
        if "case" in test:
            if previous is None:
                previous = read_counts(build, vendor)[0]
                verify_vendor_gaps(previous, guard_output)
            data = vendor_fault(test["command"], test["case"])
            result = subprocess.CompletedProcess(test["command"], 0, data)
        else:
            result = subprocess.run(test["command"], cwd=build, timeout=30,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode:
            raise ValueError(f"{name} failed: {result.stdout[-250:]}")
        if name.startswith("qemu_assert_"):
            pcs = re.findall(rb"ASSERT_PC:([0-9a-f]{8})", result.stdout)
            if len(pcs) != 1:
                raise ValueError(f"{name}: expected one assertion witness")
            calls[name] = (test["command"][-1], pcs[0].decode())
        if name in POST:
            continue
        streams = re.findall(rb"GCOV:([0-9a-f]+):END", result.stdout)
        if len(streams) != 1:
            raise ValueError(f"Expected one complete profile from {name}")
        data = bytes.fromhex(streams[0].decode())
        merged = subprocess.run(["arm-none-eabi-gcov-tool", "merge-stream"],
                                input=data, capture_output=True, check=True)
        if merged.stderr:
            raise ValueError(f"{name} merge: {merged.stderr!r}")
        if "case" in test:
            current = read_counts(build, vendor)[0]
            witnesses.extend(new_outcomes(previous, current, name))
            previous = current
        names.add(name)
    if inject:
        with (guard_output / "witnesses.csv").open("w", newline="") as stream:
            writer = csv.writer(stream)
            writer.writerow(["test", "file", "function", "graph", "line", "kind", "index", "term"])
            writer.writerows(witnesses)
    if len(names) + len(POST) != len(tests) or not names:
        raise ValueError("Incomplete test set")
    if SCHED_FAULTS - names:
        raise ValueError(f"Missing scheduler fault profiles: {sorted(SCHED_FAULTS - names)}")
    if ACL_FAULTS - names:
        raise ValueError(f"Missing ACL fault profiles: {sorted(ACL_FAULTS - names)}")
    if guard_output is not None:
        verify_assertions(calls, guard_output)
    return sorted(names)


def outcomes(unit):
    # Never merge functions with different instrumented control-flow graphs.
    groups = defaultdict(list)
    for line in unit["lines"]:
        groups[line["function_name"]].append(line)
    for name, lines in groups.items():
        graph = tuple((l["line_number"], tuple(l["block_ids"]),
                       tuple((b["source_block_id"], b["destination_block_id"]) for b in l["branches"]),
                       tuple(c["count"] for c in l["conditions"])) for l in lines)
        for line in lines:
            key = (name, graph, line["line_number"])
            for i, edge in enumerate(line["branches"]):
                yield (*key, "branch", i, "-"), edge["count"] > 0
            for i, decision in enumerate(line["conditions"]):
                count = decision["count"]
                missing = [decision["not_covered_true"], decision["not_covered_false"]]
                if count % 2 or count - sum(map(len, missing)) != decision["covered"]:
                    raise ValueError(f"Invalid condition data in {name}")
                for value, absent in zip(("true", "false"), missing):
                    for term in range(count // 2):
                        yield (*key, "mcdc", i, f"{term}:{value}"), term not in absent


VENDOR_FILES = {"tasks.c", "queue.c", "event_groups.c", "list.c", "portable/Common/mpu_wrappers_v2.c"}


def new_outcomes(previous, current, name):
    """Credit only the first merged profile that completes each outcome."""
    if previous.keys() != current.keys():
        raise ValueError("Changed profile files")
    added = []
    for path, rows in current.items():
        old = previous[path]
        if old.keys() != rows.keys() or any(old[k] and not hit for k, hit in rows.items()):
            raise ValueError(f"Changed or lost coverage in {path}")
        added.extend((name, path, *k) for k, hit in rows.items() if hit and not old[k])
    if not any(row[5] == "mcdc" for row in added):
        raise ValueError(f"No new condition outcome for {name}")
    return added


def read_counts(build, vendor):
    totals = defaultdict(dict)
    graphs = defaultdict(dict)
    raw = []
    executed = set()
    for profile in sorted(build.rglob("*.gcda")):
        run = subprocess.run(["arm-none-eabi-gcov", "-b", "-g", "-j", "-t", profile],
                             capture_output=True, check=True)
        if run.stderr:
            raise ValueError(run.stderr.decode())
        data = json.loads(run.stdout)
        raw.append(data)
        for unit in data["files"]:
            path = Path(unit["file"]).resolve().relative_to(vendor or ROOT).as_posix()
            if not path.endswith(".c"):
                continue
            executed.update(f["name"] for f in unit["functions"] if f["execution_count"])
            for (name, graph, line, kind, index, term), hit in outcomes(unit):
                variants = graphs[path, name]
                version = variants.setdefault(graph, len(variants) + 1)
                key = (name, version, line, kind, index, term)
                totals[path][key] = totals[path].get(key, False) or hit
    return totals, raw, executed


def report(build, out, tests, vendor=None, inject=False):
    prefix = "freertos" if vendor else "arm"
    # GCC emits header-only .gcno files even for disabled/filtered translation units.
    # The vendor build must supply counters for every selected translation unit.
    missing = [p for p in build.rglob("*.gcno") if not p.with_suffix(".gcda").is_file()]
    if vendor:
        selected = {Path(name).name for name in VENDOR_FILES}
        missing = [p for p in missing if p.stem in selected]
    if missing:
        raise ValueError(f"Missing counter files: {missing}")
    totals, raw, executed = read_counts(build, vendor)
    expected = {p.relative_to(ROOT).as_posix() for d in
                ("kernel/safety/src", "arch/arm-cortex-m/src", "hal/mps2")
                for p in (ROOT / d).rglob("*.c")}
    if vendor:
        expected = VENDOR_FILES
    if set(totals) != expected:
        raise ValueError(f"Unexpected profile scope: {set(totals) ^ expected}")
    with gzip.open(out / f"{prefix}-gcov.json.gz", "wt") as stream:
        json.dump({"tests": tests, "objects": raw}, stream)
    with (out / f"{prefix}-outcomes.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["file", "function", "graph", "line", "kind", "index", "term", "covered"])
        for path, results in sorted(totals.items()):
            for key, hit in sorted(results.items()):
                writer.writerow([path, *key, int(hit)])
    summary = [f"{len(tests)} QEMU profiles, {len(POST)} POST tests without dumps"]
    if vendor:
        summary.insert(0, "FreeRTOS operand faults (separate build)" if inject else "FreeRTOS baseline")
    scopes = ["", *sorted(expected)] if vendor else ["", "kernel/", "arch/", "hal/"]
    for scope in scopes:
        counts = []
        for metric in ("branch", "mcdc"):
            hits = [hit for path, results in totals.items() if path.startswith(scope)
                    for key, hit in results.items() if key[3] == metric]
            if not any(hits):
                raise ValueError(f"No {metric} evidence in {scope}")
            counts.append(f"{metric} {sum(hits)}/{len(hits)} ({100 * sum(hits) / len(hits):.2f}%)")
        summary.append(f"{scope or prefix.upper()} " + ", ".join(counts))
    print(*summary, sep="\n")
    (out / f"{prefix}-conditions.txt").write_text("\n".join(summary) + "\n")

    if vendor:
        if inject:
            from qemu_fault import CASES
            expected_cases = {f"qemu_operand_{case}" for case in CASES}
            if len(expected_cases) != 16 or not expected_cases.issubset(tests):
                raise ValueError("Incomplete operand fault suite")
            for metric, denominator in (("branch", 1064), ("mcdc", 1052)):
                hits = [hit for results in totals.values() for key, hit in results.items() if key[3] == metric]
                if len(hits) != denominator or not all(hits):
                    raise ValueError(f"Fault profile incomplete: {metric} {sum(hits)}/{len(hits)}")
        else:
            verify_vendor_gaps(totals, out)
        if not {"qemu_vendor", "qemu_vendor_priority", "qemu_vendor_cursor", "qemu_port_fp"} <= set(tests):
            raise ValueError("Missing vendor scheduling tests")
        required = {"vGrantAccessToKernelObject", "vRevokeAccessToKernelObject",
                    "vTaskSwitchContext", "xTaskIncrementTick", "vTaskSuspend", "vTaskResume",
                    "xQueueReceive", "xQueueGenericSend", "xEventGroupWaitBits", "xEventGroupSync",
                    "MPU_xQueueReceiveImpl", "MPU_xEventGroupWaitBitsImpl", "uxListRemove"}
        if not {"qemu_kernel_QUEUE", "qemu_kernel_EVENTS", "qemu_kernel_SEMAPHORE"} <= set(tests):
            raise ValueError("Missing syscall test profiles")
        if required - executed:
            raise ValueError(f"Missing kernel executions: {sorted(required - executed)}")
    elif any(not all(results.values()) for results in totals.values()):
        raise ValueError("Incomplete ARM branch or masking MC/DC coverage. See arm-outcomes.csv")


def compare_profiles(out):
    """Require the same source outcomes, even when totals alone would agree."""
    def inventory(directory):
        with (directory / "freertos-outcomes.csv").open() as stream:
            rows = csv.reader(stream)
            next(rows)
            return sorted(row[:-1] for row in rows)

    if inventory(out) != inventory(out / "operand-faults"):
        raise ValueError("Operand profile changed FreeRTOS outcome identities")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build-qemu"))
    parser.add_argument("--freertos", action="store_true", help="Profile FreeRTOS C in separate images")
    args = parser.parse_args()
    base = args.build_dir.resolve()
    out = base / "qa"
    os.chdir(ROOT)
    vendor = base / "_deps/freertos_kernel-src"
    if not (vendor / "tasks.c").is_file():
        raise ValueError("Configure the standard QEMU build first")
    out.mkdir(exist_ok=True)
    for inject in ([False, True] if args.freertos else [False]):
        dest = out / "operand-faults" if inject else out
        dest.mkdir(exist_ok=True)
        measure(base, vendor, dest, args, inject)
    if args.freertos:
        compare_profiles(out)


def measure(base, vendor, out, args, inject):
    with tempfile.TemporaryDirectory(dir=base, prefix="gcov-") as work:
        build = Path(work)
        subprocess.run(["cmake", "-S", ".", "-B", build, "-DTARGET_ARCH=arm-cortex-m",
                        "-DSAFETY_ASIL_D=ON", "-DOPENSAFETY_QEMU_SMOKE=ON", "-DOPENSAFETY_QA=ON",
                        "-DOPENSAFETY_FREERTOS_COVERAGE=ON" if args.freertos else "-DOPENSAFETY_ARM_COVERAGE=ON",
                        "-DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-arm-cortex-m4.cmake",
                        *(["-DOSR_FAULT_PROFILE=ON"] if inject else []),
                        f"-DFETCHCONTENT_SOURCE_DIR_FREERTOS_KERNEL={vendor}"], check=True)
        subprocess.run(["cmake", "--build", build, "--parallel", "4"], check=True)
        tests = collect(build, out if args.freertos else None, inject, vendor)
        report(build, out, tests, vendor if args.freertos else None, inject)


if __name__ == "__main__":
    main()
