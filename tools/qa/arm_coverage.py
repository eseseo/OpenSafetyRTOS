"""Measure AN386 executable entry points using QEMU TB execution traces."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SCOPE = ("kernel/safety/", "hal/mps2/", "arch/arm-cortex-m/")
ASSEMBLY = {"Reset_Handler", "osr_march_ram", "osr_ram_failure", "osr_rom_failure"}
TRACE = re.compile(r"Trace \d+: .*?\[[\da-fA-F]+/([\da-fA-F]+)/")


def entries(image):
    symbols = subprocess.check_output(["arm-none-eabi-nm", "-nl", image], text=True)
    if "MPU_xStreamBufferGetStaticBuffers" in symbols:
        raise ValueError(f"Unexpected stream buffer wrapper in {image}")
    # nm reports T for linker boundaries and vector data in executable sections.
    # Restrict C entries to ELF STT_FUNC symbols, including local functions.
    table = subprocess.check_output(["arm-none-eabi-objdump", "-t", image], text=True)
    functions = {line.split()[-1] for line in table.splitlines()
                 if re.match(r"^[0-9a-fA-F]+\s+\w+\s+F\s+", line)}
    result = {}
    for line in symbols.splitlines():
        match = re.match(r"^([0-9a-fA-F]+) [Tt] (\S+)\s+(.+):\d+", line)
        if not match:
            continue
        pc, name, path = match.groups()
        if name not in functions and name not in ASSEMBLY:
            continue
        path = Path(path).resolve()
        if not path.is_relative_to(ROOT):
            continue
        source = path.relative_to(ROOT).as_posix()
        if source.startswith(SCOPE) or name in ASSEMBLY:
            # The four exception aliases share one physical entry.
            result.setdefault(int(pc, 16), (source, []))[1].append(name)
    if not result:
        raise ValueError(f"No line symbols in {image}. Configure OPENSAFETY_QA=ON")
    return result


def run_test(command, addresses, work):
    # The two negative POST tests launch QEMU through post_rejection.py.
    index = next(i for i, arg in enumerate(command) if Path(arg).name == "qemu-system-arm")
    trace = work / "exec.log"
    wrapper = work / "trace-qemu"
    filters = ",".join(f"0x{pc:x}+1" for pc in addresses)
    args = [command[index], "-d", "exec,nochain", "-dfilter", filters, "-D", str(trace)]
    wrapper.write_text('#!/bin/sh\nexec ' + shlex.join(args) + ' "$@"\n')
    wrapper.chmod(0o700)
    command[index] = str(wrapper)
    subprocess.run(command, check=True, timeout=30, capture_output=True)
    with trace.open() as logs:
        return {int(m[1], 16) for line in logs if (m := TRACE.match(line))}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build-qemu"))
    build = parser.parse_args().build_dir.resolve()
    out = build / "qa"
    out.mkdir(exist_ok=True)
    tests = json.loads(subprocess.check_output(
        ["ctest", "--test-dir", build, "--show-only=json-v1"]))["tests"]
    seen = {}
    rows = []
    for test in tests:
        cmd = test["command"]
        image = Path(next(arg for arg in cmd if arg.endswith(".elf")))
        digest = hashlib.sha256(image.read_bytes()).hexdigest()
        addresses = entries(image)
        with tempfile.TemporaryDirectory() as directory:
            hits = run_test(cmd, addresses, Path(directory))
        names = {name for pc, (_, aliases) in addresses.items() if pc in hits for name in aliases}
        if not {"Reset_Handler", "osr_march_ram"} <= names:
            raise ValueError(f"Incomplete QEMU trace for {test['name']}")
        for pc, (source, aliases) in addresses.items():
            symbol = "|".join(sorted(aliases))
            key = (source, symbol)
            seen[key] = seen.get(key, False) or pc in hits
            rows.append([test["name"], image.name, digest, source, symbol, hex(pc), int(pc in hits)])
    with (out / "arm-entries.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["test", "input_image", "input_sha256", "source", "entry", "pc", "hit"])
        writer.writerows(rows)
    summary = [f"QEMU entry coverage {sum(seen.values())}/{len(seen)} across {len(tests)} tests"]
    for source in sorted({key[0] for key in seen}):
        values = [hit for (path, _), hit in seen.items() if path == source]
        summary.append(f"{source} {sum(values)}/{len(values)}")
    summary.extend(f"MISS {path} {name}" for (path, name), hit in sorted(seen.items()) if not hit)
    print(*summary, sep="\n")
    (out / "arm-summary.txt").write_text("\n".join(summary) + "\n")
    covered = {alias for (_, name), hit in seen.items() if hit for alias in name.split("|")}
    required = ASSEMBLY | {"mps2_mpu_monitor_check", "Timer0_Handler", "safety_mpu_init",
                           "safety_mpu_integrity_check", "safety_fault_handle", "HardFault_Handler"}
    measured = {source for source, _ in seen}
    missing = {p.relative_to(ROOT).as_posix() for folder in SCOPE
               for p in (ROOT / folder).rglob("*.c")} - measured
    if missing:
        raise ValueError(f"No linked entries for project source files: {sorted(missing)}")
    if required - covered:
        raise ValueError(f"Required entries missing: {sorted(required - covered)}")


if __name__ == "__main__":
    main()
