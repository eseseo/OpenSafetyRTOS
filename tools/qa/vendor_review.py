"""Site-level triage for the pinned FreeRTOS ARM_CM4_MPU build. No waivers."""
from collections import Counter
import csv
import hashlib
from pathlib import Path
import re
import subprocess


def used_macros(args, entry, macros):
    # GCC -dU emits definitions only when expanded or tested for definedness.
    pp = subprocess.check_output([*args, "-E", "-dU"], cwd=entry["directory"], text=True)
    for name in re.findall(r"^#define (\w+)", pp, re.M):
        macros[name].add(Path(entry["file"]).name)


def decision(item, macros):
    r = item["rule"].removeprefix("misra-c2012-")
    f = Path(item["file"]).name
    src = item["source"]
    if item["review"] == "outside-compiler-input":
        return "OUT", "Recheck compiler dependencies on port or libc change"
    if item["review"] == "idle-terminator-review":
        return "FP", "IDLE terminates at index 4 before index 6 (tasks.c:3606-3608)"
    if r == "2.5":
        name = re.match(r"#define\s+(\w+)", src)[1]
        if name in macros:
            return "USE", name + " tested/expanded in " + " ".join(sorted(macros[name]))
        return "CFG", name + " not observed by -dU in build; check external clients"
    if r == "12.3" and re.match(r"(u?int32_t|U?BaseType_t|EventBits_t) ", src):
        return "FP", "Comma separates declarators in a typed declaration"
    if r == "knownConditionTrueFalse" and "xConstTickCount" in src:
        return "FP", "Unsigned tick wraps to zero; test delayed-list swap at rollover"
    if r == "17.3":
        if "__asm" in src:
            return "FP", "Inline assembly keyword; inspect compiler extension and instructions"
        if "YIELD" in src or "BARRIER" in src:
            return "ABI", "Inspect expanded scheduler macro and DSB/ISB or memory clobber"
        if f == "mpu_wrappers_v2_asm.c":
            return "ABI", "Check naked wrapper against SVC number and privileged implementation"
    if r == "2.7":
        if f == "portmacro.h":
            return "FP", "Parameter is an input operand of the inline assembly"
        return "ABI", "Verify argument registers survive naked wrapper and exception entry"
    if r == "11.4":
        if f == "mpu_wrappers_v2.c":
            return "HANDLE", "Review external index range, object kind and internal handle conversion"
        if f == "tasks.c" or "Stack" in src:
            return "ADDR", "Verify stack alignment, address width and inclusive bounds"
        if "#define" in src or "NVIC" in src or "VTOR" in src:
            return "ADDR", "Check MMIO width, volatile access and AN386 system address"
        return "ADDR", "Check MPU region base, alignment and end address against allocation"
    if r == "11.3":
        if "List" in src or "LIST" in src:
            return "LAYOUT", "Check mini-list sentinel common prefix, alignment and dereferences"
        return "LAYOUT", "Compare static storage size, alignment and effective type with kernel object"
    if r == "11.2":
        return "HANDLE", "Check opaque handle registration and object type before lookup"
    if r == "11.1":
        return "ABI", "Check task entry Thumb address mask and initial stacked xPSR"
    if r == "11.6":
        return "ADDR", "Check 32-bit MPU address arithmetic and task context representation"
    if r == "18.4":
        return "ADDR", ("Check queue byte offsets against buffer capacity" if f == "queue.c"
                        else "Check exception stack pointer arithmetic and frame size")
    if r == "19.2":
        return "LAYOUT", "Check selected queue or semaphore union member and static storage ABI"
    if r == "5.8":
        return "LINK", "Check extern and definition for compatible type, volatile qualifier and single owner"
    if r == "5.9":
        return "LINK", ("Header static inline replicated across units; compare definitions" if f == "portmacro.h"
                        else "Distinct scheduler flags have the same local name; verify independent writers")
    if r == "5.5":
        return "LINK", "Check kernel API identifier against MPU macro remapping in consumer translation units"
    if r == "8.4":
        return "LINK", "Verify shared declaration of privileged symbol and linker section"
    if r == "8.5":
        return "LINK", "Compare original task prototype and wrapper prototype after preprocessing"
    if r == "8.7":
        return "LINK", "Check external callers, assembly and system call table before restricting linkage"
    if r == "8.9":
        return "LINK", "Check debugger visibility and lifetime of shared scheduler or NVIC state"
    if r == "10.8":
        return "INT", "Verify unsigned alignment mask complement before conversion"
    if r in {"7.2", "10.4"}:
        return "INT", ("Verify expanded literal suffix and register width" if r == "7.2"
                       else "Check signedness and promotions of operands after macro expansion")
    if r == "14.2":
        return "FLOW", "MPU size doubles while encoding increments to 31; test 32-byte and 4-GiB bounds"
    if r == "15.4":
        return "FLOW", "Check empty list and not-yet-due exits from delayed-task loop"
    if r == "15.5":
        return "FLOW", "Review early exits for critical section, privilege and lock restoration"
    if r == "17.8":
        return "FLOW", ("Check local timeout reset on scheduler state" if f == "event_groups.c"
                        else "Check priority clamp and privilege bit removal")
    if r == "20.5":
        return "CFG", "Check undef scope after privileged FreeRTOS header inclusion"
    if r == "20.1":
        return "CFG", "Check conditional extension header and insertion point before enabling it"
    if r == "20.2":
        return "CFG", "Review legacy portable include path; verify actual selected port with -MM"
    if r == "20.7":
        return "CFG", "Distinguish declaration parameters from expressions; check argument grouping"
    if r in {"2.3", "2.4", "unusedStructMember"}:
        return "CFG", "Check disabled feature, external type consumers and static object ABI"
    if r == "unreadVariable":
        return "FLOW", "Inspect access-control or feature guards and dominating initialization"
    if r in {"constParameterPointer", "constVariablePointer", "variableScope"}:
        return "QA", "Check callback ABI, pointee mutation and smallest valid lifetime"
    raise ValueError(f"Unreviewed vendor rule {r} in {f}")


def baseline_site(site, vendor):
    # Cppcheck's cross-unit 5.8 report can select either function-local
    # declaration. Keep the observed row in the evidence and verify both.
    file, line, column, rule, severity, source = site
    if (file == "portable/GCC/ARM_CM4_MPU/port.c" and line in {"529", "660"}
            and column == "29" and rule == "misra-c2012-5.8"
            and severity == "style" and source == "extern TaskHandle_t pxCurrentTCB;"):
        lines = (vendor / file).read_text().splitlines()
        if [i for i, text in enumerate(lines, 1) if text.strip() == source] != [529, 660]:
            raise ValueError("Changed pxCurrentTCB declarations; review port linkage")
        return [file, "529", column, rule, severity, source]
    return site


def review(out, macros, vendor):
    counts = Counter()
    identified = set()
    actual = Counter()
    records = []
    context = {}
    with (out / "freertos.csv").open(newline="") as stream:
        for item in csv.DictReader(stream):
            if item["scan"] != "kernel":
                continue
            category, basis = decision(item, macros)
            site = [item[x] for x in ("file", "line", "column", "rule", "severity", "source")]
            canonical = baseline_site(site, vendor)
            key = hashlib.sha256("\n".join(canonical).encode()).hexdigest()[:20]
            if category != "OUT":
                actual[(key, *canonical[:5], category)] += 1
            if key in identified:
                raise ValueError(f"Duplicate FreeRTOS review ID {key}")
            identified.add(key)
            counts[category] += 1
            file, number = site[0], int(site[1])
            if file not in context:
                context[file] = (vendor / file).read_text().splitlines()
            # A nearby supplier comment is a pointer for review, not an approval.
            nearby = context[file][max(0, number - 5):number]
            refs = re.findall(r"MISRA Ref ([0-9.]+)", " ".join(nearby))
            anchor = next((line.strip() for line in reversed(nearby)
                           if line.strip() not in ("", "{", "}")), site[-1])
            records.append((key, *site[:5], category, basis, " ".join(refs), anchor[:105]))
    with (out / "freertos-review.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["id", "file", "line", "column", "rule", "severity", "category", "basis", "nearby_ref", "anchor"])
        writer.writerows(sorted(records, key=lambda x: (x[1], int(x[2]), x[4], int(x[3]))))
    # Keep the compiler-input sites stable even when other ports differ by OS.
    with Path(__file__).with_name("freertos-sites.csv").open(newline="") as stream:
        baseline = Counter(tuple(row) for row in list(csv.reader(stream))[1:])
    if actual != baseline:
        new = list((actual - baseline).elements())
        removed = list((baseline - actual).elements())
        raise ValueError(f"Review FreeRTOS site changes: +{len(new)} -{len(removed)} "
                         f"examples {new[:2]} {removed[:2]}")
    return counts
