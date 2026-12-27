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


def collect(build):
    tests = json.loads(subprocess.check_output(
        ["ctest", "--test-dir", build, "--show-only=json-v1"]))["tests"]
    names = set()
    for test in tests:
        name = test["name"]
        result = subprocess.run(test["command"], cwd=build, timeout=30,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode:
            raise ValueError(f"{name} failed: {result.stdout[-250:]}")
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
        names.add(name)
    if len(names) + len(POST) != len(tests) or not names:
        raise ValueError("Incomplete test set")
    if SCHED_FAULTS - names:
        raise ValueError(f"Missing scheduler fault profiles: {sorted(SCHED_FAULTS - names)}")
    if ACL_FAULTS - names:
        raise ValueError(f"Missing ACL fault profiles: {sorted(ACL_FAULTS - names)}")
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


def report(build, out, tests, vendor=None):
    prefix = "freertos" if vendor else "arm"
    # GCC emits header-only .gcno files even for disabled/filtered translation units.
    # The vendor build must supply counters for every selected translation unit.
    missing = [p for p in build.rglob("*.gcno") if not p.with_suffix(".gcda").is_file()]
    if vendor:
        selected = {Path(name).name for name in VENDOR_FILES}
        missing = [p for p in missing if p.stem in selected]
    if missing:
        raise ValueError(f"Missing counter files: {missing}")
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
    with tempfile.TemporaryDirectory(dir=base, prefix="gcov-") as work:
        build = Path(work)
        subprocess.run(["cmake", "-S", ".", "-B", build, "-DTARGET_ARCH=arm-cortex-m",
                        "-DSAFETY_ASIL_D=ON", "-DOPENSAFETY_QEMU_SMOKE=ON", "-DOPENSAFETY_QA=ON",
                        "-DOPENSAFETY_FREERTOS_COVERAGE=ON" if args.freertos else "-DOPENSAFETY_ARM_COVERAGE=ON",
                        "-DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-arm-cortex-m4.cmake",
                        f"-DFETCHCONTENT_SOURCE_DIR_FREERTOS_KERNEL={vendor}"], check=True)
        subprocess.run(["cmake", "--build", build, "--parallel", "4"], check=True)
        report(build, out, collect(build), vendor if args.freertos else None)


if __name__ == "__main__":
    main()
