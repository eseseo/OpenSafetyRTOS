"""Observe Thumb instruction PCs and direct conditional transfers in AN386 images."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

from arm_coverage import TRACE

BOOT = {"Reset_Handler": "startup.S", "osr_march_ram": "boot_post.S"}
PORT_GUARDS = {
    "qemu_port_svc_vector": "xPortStartScheduler",
    "qemu_port_pendsv_vector": "xPortStartScheduler",
    "qemu_port_critical": "vPortExitCritical",
    "qemu_port_end": "vPortEndScheduler",
    "qemu_port_priority": "vPortValidateInterruptPriority",
    "qemu_port_grouping": "vPortValidateInterruptPriority",
}
TESTS = {
    **{test: {function} for test, function in PORT_GUARDS.items()},
    "qemu_port_bounds": {"vSystemCallEnter", "vSystemCallExit", "xPortIsAuthorizedToAccessBuffer",
                         "vPortStoreTaskMPUSettings", "vPortEndScheduler"},
    "qemu_port_fp": {"xPortPendSVHandler", "vSystemCallEnter", "vSystemCallExit", "vSVCHandler_C",
                     "vPortSwitchToUserMode", "xIsPrivileged", "vResetPrivilege", "vPortValidateInterruptPriority"},
    "qemu_cortex_m4_boot": {"Reset_Handler", "osr_march_ram", "xPortPendSVHandler",
                            "vPortSVCHandler", "prvRestoreContextOfFirstTask",
                            "MPU_vTaskDelay", "vSystemCallEnter", "vSystemCallExit"},
    "qemu_kernel_SEMAPHORE": {"MPU_xQueueSemaphoreTake"},
    "qemu_kernel_QUEUE": {"MPU_xQueueReceive", "MPU_xQueueGenericSend"},
    "qemu_kernel_EVENTS": {"MPU_xEventGroupWaitBitsEntry", "MPU_xEventGroupSync"},
    "qemu_arch_mpu_hardfault": {"HardFault_Handler"},
    "qemu_null_frame": {"HardFault_Handler"},
    "qemu_march_control": {"Reset_Handler", "osr_march_ram", "xPortPendSVHandler"},
    "qemu_ram_post_rejection": {"osr_ram_failure", "post_failure"},
    **{f"qemu_ram_post_rejection_{n}": {"osr_ram_failure", "post_failure"} for n in range(2, 6)},
    "qemu_march_rom_post_rejection": {"osr_rom_failure", "post_failure"},
    "qemu_rom_post_rejection": {"osr_rom_failure", "post_failure"},
}
COND = re.compile(r"(?:b(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)|cbn?z)(?:\.[nw])?$")
INSN = re.compile(r"^\s*([0-9a-f]+):\s+([0-9a-f]{4}(?: [0-9a-f]{4})?)\s+([a-z][\w.]*)\s*(.*)$")


def decode(line):
    match = INSN.match(line)
    if not match:
        return None
    address, encoding, op, operands = match.groups()
    pc = int(address, 16)
    size = 2 * len(encoding.split())
    target = None
    if COND.fullmatch(op):
        address = operands.split(",")[-1].strip().split()[0]
        target = int(address, 16)
        if target == pc + size:
            raise ValueError(f"Indistinguishable branch outcomes at {line}")
    return pc, size, op, target


def inventory(image, test):
    nm = subprocess.check_output(["arm-none-eabi-nm", "-nl", image], text=True)
    sources = {}
    labels = {}
    for line in nm.splitlines():
        match = re.match(r"^([0-9a-f]+) [TtWw] (\S+)\s+(.+):\d+", line)
        if match:
            address, name, path = match.groups()
            labels[name] = int(address, 16)
            if "/portable/GCC/ARM_CM4_MPU/" in path:
                sources[name] = Path(path).name
    if test in {"qemu_cortex_m4_boot", "qemu_march_control"} or "post_rejection" in test:
        sources.update(BOOT)
    if "HardFault_Handler" in TESTS[test]:
        sources["HardFault_Handler"] = "fault_handlers.c"
    table = subprocess.check_output(["arm-none-eabi-objdump", "-t", image], text=True)
    spans = []
    for line in table.splitlines():
        fields = line.split()
        if len(fields) == 6 and fields[2] == "F" and fields[-1] in sources:
            start, size, name = int(fields[0], 16), int(fields[4], 16), fields[-1]
            if not size:
                raise ValueError(f"Missing extent for {name}")
            spans.append((start, start + size, sources[name], name))
    dump = subprocess.check_output(["arm-none-eabi-objdump", "-d", image], text=True)
    code = {row[0]: row[1:] for line in dump.splitlines() if (row := decode(line))}
    blocks = {}
    for start, end, source, name in spans:
        if start not in code:
            raise ValueError(f"Unparsed entry {name}")
        rows = [(pc, *code[pc]) for pc in range(start, end, 2) if pc in code]
        # Keep different instruction layouts separate, independent of link address.
        layout = tuple((pc-start, size, op, dest-start if dest is not None else None)
                       for pc, size, op, dest in rows)
        blocks[source, name, layout] = rows
    return labels, spans, blocks


def trace(command, spans, work):
    index = next(i for i, arg in enumerate(command) if Path(arg).name == "qemu-system-arm")
    logfile = work / "trace.log"
    wrapper = work / "trace-qemu"
    filters = ",".join(f"0x{a:x}+0x{b-a:x}" for a, b, _, _ in spans)
    args = [command[index], "-accel", "tcg,one-insn-per-tb=on", "-d", "exec,nochain",
            "-dfilter", filters, "-D", str(logfile)]
    wrapper.write_text('#!/bin/sh\nexec ' + shlex.join(args) + ' "$@"\n')
    wrapper.chmod(0o700)
    command[index] = str(wrapper)
    subprocess.run(command, check=True, capture_output=True, timeout=45)
    hits, edges = set(), set()
    previous = None
    with logfile.open() as log:
        for line in log:
            match = TRACE.match(line)
            if match:
                pc = int(match[1], 16)
                hits.add(pc)
                edges.add((previous, pc))
                previous = pc
    return hits, edges


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=Path("build-qemu"))
    build = parser.parse_args().build_dir.resolve()
    tests = json.loads(subprocess.check_output(
        ["ctest", "--test-dir", build, "--show-only=json-v1"]))["tests"]
    commands = {t["name"]: t["command"] for t in tests}
    out = build / "qa"
    out.mkdir(exist_ok=True)
    totals = {}
    locations = {}
    variants = {}
    with (out / "arm-instructions.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["test", "input_sha256", "source", "function", "layout", "pc",
                         "mnemonic", "kind", "destination", "observed"])
        for test, required in TESTS.items():
            cmd = commands[test]
            image = Path(next(arg for arg in cmd if arg.endswith(".elf")))
            digest = hashlib.sha256(image.read_bytes()).hexdigest()
            if test.startswith("qemu_kernel_"):
                required = required | {"vPortGrantAccessToKernelObject", "vPortRevokeAccessToKernelObject",
                                       "xPortIsAuthorizedToAccessKernelObject"}
            labels, spans, blocks = inventory(image, test)
            with tempfile.TemporaryDirectory() as directory:
                hits, edges = trace(cmd, spans, Path(directory))
            if test in PORT_GUARDS:
                # An arbitrary assertion elsewhere must not satisfy the test.
                code = subprocess.check_output(["arm-none-eabi-objdump",
                                                "--disassemble=" + PORT_GUARDS[test], image], text=True)
                calls = {row[0] for line in code.splitlines()
                         if "<__wrap_osr_boot_test_fail>" in line and (row := decode(line))}
                if not calls.intersection(hits):
                    raise ValueError(f"{test} missed its port assertion")
            if test == "qemu_port_fp":
                for function, prefix, count in (("xPortPendSVHandler", ("vldm", "vstm"), 6),
                                                ("vSystemCallEnter", ("vpush", "vpop"), 2),
                                                ("vSystemCallExit", ("vpush", "vpop"), 2)):
                    fp = {pc for (_, name, _), rows in blocks.items() if name == function
                          for pc, _, op, _ in rows if op.startswith(prefix)}
                    if len(fp) != count or not fp <= hits:
                        raise ValueError(f"Missing extended-frame instructions in {function}: {fp - hits}")
            if test.startswith("qemu_ram_post_rejection"):
                phase = int(cmd[-1])
                checks = sorted(pc for rows in blocks.values() for pc, _, _, target in rows
                                if target == labels["osr_ram_failure"])
                if len(checks) != 5 or [i for i, pc in enumerate(checks, 1)
                                        if (pc, labels["osr_ram_failure"]) in edges] != [phase]:
                    raise ValueError(f"Wrong March failure site in {test}")
            missing = {name for name in required if labels.get(name) not in hits}
            if missing:
                raise ValueError(f"{test} missing trace entries {missing}")
            for (source, name, layout), rows in blocks.items():
                versions = variants.setdefault((source, name), {})
                version = versions.setdefault(layout, len(versions) + 1)
                for pc, size, op, target in rows:
                    outcomes = [("pc", None, pc in hits)]
                    if target is not None:
                        for kind, dest in (("taken", target), ("fallthrough", pc + size)):
                            if not any(a <= dest < b for a, b, _, _ in spans):
                                raise ValueError(f"Untraced destination {name} {dest:x}")
                            outcomes.append((kind, hex(dest), (pc, dest) in edges))
                    for kind, dest, hit in outcomes:
                        key = (source, name, version, pc - rows[0][0], kind)
                        totals[key] = totals.get(key, False) or hit
                        locations.setdefault(key, (op, test, digest, hex(pc), dest))
                        writer.writerow([test, digest, source, name, version, hex(pc), op, kind, dest, int(hit)])
    # A miss in one image may be covered by the same layout elsewhere.
    with (out / "arm-instruction-gaps.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["source", "function", "layout", "offset", "kind", "mnemonic",
                         "example_test", "input_sha256", "pc", "destination"])
        for key, observed in sorted(totals.items()):
            if not observed:
                writer.writerow([*key, *locations[key]])
    port_gaps = {}
    for (source, function, _, _, kind), hit in totals.items():
        if source == "port.c" and not hit and kind != "pc":
            port_gaps[function] = port_gaps.get(function, 0) + 1
    print("Unobserved port directions by function", port_gaps)
    # Link layouts vary between host toolchains. Require review for any new
    # missed direction outside the three documented groups.
    limits = {"xPortStartScheduler": 6, "vSystemCallExit": 1,
              "xPortIsAuthorizedToAccessBuffer": 1}
    if any(n > limits.get(fn, 0) for fn, n in port_gaps.items()):
        raise ValueError(f"Review port branch gaps: {port_gaps}")
    summary = []
    for source in sorted(set(BOOT.values()) | {"port.c", "mpu_wrappers_v2_asm.c", "fault_handlers.c"}):
        pcs = [hit for key, hit in totals.items() if key[0] == source and key[-1] == "pc"]
        branches = [hit for key, hit in totals.items() if key[0] == source and key[-1] != "pc"]
        if not any(pcs) or (branches and not any(branches)):
            raise ValueError(f"No execution evidence for {source}")
        if source == "startup.S" and (not branches or not all(branches)):
            raise ValueError("Incomplete reset handler conditional transfers")
        if source == "mpu_wrappers_v2_asm.c" and (len(branches) != 48 or not all(branches) or not all(pcs)):
            raise ValueError("Expected both paths of all 24 linked syscall wrappers")
        coverage = f"{sum(branches)}/{len(branches)}" if branches else "N/A"
        summary.append(f"{source} PC {sum(pcs)}/{len(pcs)}, conditional transfers {coverage}")
    print(*summary, sep="\n")
    (out / "arm-instructions.txt").write_text("\n".join(summary) + "\n")


if __name__ == "__main__":
    main()
