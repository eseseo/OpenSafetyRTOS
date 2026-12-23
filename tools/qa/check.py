#!/usr/bin/env python3
"""Run the repository's Cppcheck and MISRA C:2012 regression checks."""
import argparse
import csv
from collections import Counter
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

import freertos

ROOT = Path(__file__).resolve().parents[2]
BASELINE = ROOT / "tools/qa/findings.txt"
VERSION = "Cppcheck 2.20.0"
FLAGS = ["--std=c99", "--platform=arm32-wchar_t4", "--addon=misra",
         "--enable=style,warning,performance,portability,missingInclude", "--xml", "--xml-version=2",
         "-D__arm__=1", "-D__thumb__=1", "-DSAFETY_ASIL_D=1",
         "-DSAFETY_ASIL_D_PARTITION=1", "-DARCH_ARM_CORTEX_M4=1",
         "-DARCH_ARM_CORTEX_M=1"]


def run_scan(command, sources, report):
    result = subprocess.run(command + [str(path) for path in sources],
                            capture_output=True, text=True)
    report.write_text(result.stderr)
    result.check_returncode()
    xml = ET.fromstring(result.stderr)
    if xml.tag != "results" or xml.find("errors") is None:
        raise ValueError("Missing Cppcheck results")
    for path in sources:
        if f"Checking {path} ..." not in result.stdout:
            raise ValueError(f"Missing translation unit in scan: {path}")
    return xml.findall("errors/error")


def check_analyzer(command, output):
    # A missing addon or disabled style checks can otherwise yield a clean XML file.
    with tempfile.TemporaryDirectory() as directory:
        probe = Path(directory) / "probe.c"
        probe.write_text("int probe(int n) { if (n) { return 0; } return 1; }\n"
                         "int bad(void) { int a[2]; a[3] = 1; return a[3]; }\n")
        errors = run_scan(command, [probe], output / "probe.xml")
        ids = {error.attrib["id"] for error in errors}
        if not {"misra-c2012-15.5", "arrayIndexOutOfBounds"} <= ids:
            raise ValueError(f"Analyzer self-test failed: {sorted(ids)}")


def review_register(output):
    """Keep every accepted diagnostic tied to a documented disposition."""
    cases = {
        "FP1": "17.3", "FP2": "20.7", "FP3": "2.5", "FP4": "8.7",
        "D01": "11.4", "D02": "11.4", "D03": "11.5", "D04": "2.5", "D05": "8.7",
        "QA1": "constParameterCallback",
    }
    register = BASELINE.with_name("dispositions.csv")
    seen = set()
    tracked = Counter()
    counts = Counter()
    with register.open(newline="") as stream:
        for row in csv.DictReader(stream):
            ident, case = row["id"], row["case"]
            key, rule = row["active_finding"], row["rule"]
            if not ident or ident in seen or not row["basis"]:
                raise ValueError(f"Invalid review record {ident}")
            seen.add(ident)
            if case == "FIX":
                if key != "-":
                    raise ValueError(f"Fixed record still active: {ident}")
                continue
            if (case not in cases or cases[case] != rule.removeprefix("misra-c2012-")
                    or f" | {rule} | " not in key):
                raise ValueError(f"Unclassified diagnostic {ident}")
            tracked[key] += 1
            counts[case] += 1
    if not {f"Q{i:03}" for i in range(1, 188)} <= seen:
        raise ValueError("Incomplete original 187-finding register")
    if tracked != Counter(BASELINE.read_text().splitlines()):
        raise ValueError("Mismatch between findings.txt and dispositions.csv")
    (output / register.name).write_bytes(register.read_bytes())
    return tracked, counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build-qemu"))
    parser.add_argument("--strict", action="store_true", help="Fail on existing findings too")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    os.chdir(ROOT)
    output = build / "qa"
    output.mkdir(parents=True, exist_ok=True)
    vendor = build / "_deps/freertos_kernel-src"
    includes = [Path("kernel/safety/include"), Path("arch/arm-cortex-m/include"),
                Path("hal/mps2"), Path("tests/integration/qemu-cortex-m4"),
                vendor / "include", vendor / "portable/GCC/ARM_CM4_MPU"]
    for header in [vendor / "include/FreeRTOS.h", vendor / "portable/GCC/ARM_CM4_MPU/portmacro.h"]:
        if not header.is_file():
            raise ValueError(f"Configure the QEMU build first. Missing {header}")
    version = subprocess.check_output(["cppcheck", "--version"], text=True).strip()
    if version != VERSION:
        raise ValueError(f"Expected {VERSION}, found {version}")
    command = ["cppcheck", *FLAGS, *[f"-I{path}" for path in includes]]
    check_analyzer(command, output)
    sources = []
    for directory in ("kernel/safety/src", "arch/arm-cortex-m/src", "hal/mps2"):
        files = sorted(Path(directory).rglob("*.c"))
        if not files:
            raise ValueError(f"No C sources in {directory}")
        sources.extend(files)
    errors = run_scan(command, sources, output / "cppcheck.xml")
    freertos.analyze(build, vendor, errors, FLAGS, run_scan)
    current = Counter()
    diagnostics = []
    external = 0
    for error in errors:
        rule = error.attrib["id"]
        # Cppcheck models these C99 headers without the target libc sources.
        if rule == "missingIncludeSystem" and error.attrib["msg"].startswith((
                "Include file: <stdint.h> ", "Include file: <stddef.h> ",
                "Include file: <stdbool.h> ")):
            continue
        loc = error.find("location")
        if loc is None or error.attrib["severity"] != "style":
            raise ValueError(f"{rule}: {error.attrib['msg']} (see {output}/cppcheck.xml)")
        path = Path(loc.attrib["file"]).resolve()
        if path.is_relative_to(vendor.resolve()):
            external += 1
            continue
        relative = path.relative_to(ROOT)
        line = int(loc.attrib["line"])
        if line < 1:
            raise ValueError(f"Invalid location for {rule} in {relative}")
        source = path.read_text().splitlines()[line - 1].strip()
        key = f"{relative} | {rule} | {source}"
        current[key] += 1
        diagnostics.append((key, f"{relative}:{line}:{loc.get('column', '0')} {rule}"))
    (output / "findings.txt").write_text("".join(key + "\n" for key in sorted(current.elements())))
    baseline, counts = review_register(output)
    new = current - baseline
    removed = baseline - current
    misra = sum(" | misra-c2012-" in key for key, _ in diagnostics)
    summary = (f"{version}, {len(sources)} C files, {misra} MISRA and "
               f"{len(diagnostics)-misra} other project findings, {external} dependency findings. "
               f"New {sum(new.values())}, removed {sum(removed.values())}.")
    summary += " Tracked cases " + ", ".join(f"{k}={v}" for k, v in sorted(counts.items()))
    print(summary)
    (output / "summary.txt").write_text(summary + "\n" + "\n".join(
        text for _, text in diagnostics) + "\n")
    for key, message in diagnostics:
        if args.strict or key in new:
            print(message, file=sys.stderr)
    if removed:
        print("Review removals in findings.txt and mark the corresponding dispositions.csv records FIX.", file=sys.stderr)
    return int(bool(new or removed or (args.strict and current)))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, csv.Error, ET.ParseError, subprocess.CalledProcessError) as exc:
        print(f"QA execution failed: {exc}", file=sys.stderr)
        sys.exit(2)
