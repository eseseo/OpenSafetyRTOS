"""Separate vendor translation-unit findings from the project's included headers."""
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
import shlex
import subprocess

from vendor_review import review, used_macros


def classify(path, rule, text, included):
    if path not in included:
        return "outside-compiler-input"
    if rule == "misra-c2012-2.5":
        return "macro-use-review"
    if rule in {"misra-c2012-2.3", "misra-c2012-2.4", "misra-c2012-8.7"}:
        return "type-or-linkage-review"
    if rule == "misra-c2012-17.3" and "__asm" in text:
        return "assembly-review"
    if rule == "misra-c2012-2.7" and path.name == "portmacro.h":
        return "asm-operand-review"
    if rule == "misra-c2012-12.3" and text == "uint32_t ulOriginalBASEPRI, ulNewBASEPRI;":
        return "declaration-comma"
    if rule == "misra-c2012-19.2":
        return "union-layout-review"
    if rule.startswith(("misra-c2012-10.", "misra-c2012-7.")):
        return "integer-type-review"
    if rule.startswith(("misra-c2012-11.", "misra-c2012-18.")):
        return "pointer-review"
    if rule.startswith("misra-c2012-20."):
        return "preprocessor-review"
    return "manual-review"


def analyze(build, vendor, project_errors, flags, run_scan):
    out = build / "qa"
    commands = json.loads((build / "compile_commands.json").read_text())
    sources = sorted({Path(x["file"]) for x in commands if x["file"].endswith(".c")
                      and Path(x["file"]).is_relative_to(vendor)})
    required = {"tasks.c", "portable/GCC/ARM_CM4_MPU/port.c", "portable/Common/mpu_wrappers_v2.c"}
    if not required <= {p.relative_to(vendor).as_posix() for p in sources}:
        raise ValueError("Missing FreeRTOS kernel or MPU port in compilation database")
    config = Path("tests/integration/qemu-cortex-m4")
    includes = [f"-I{vendor}/include", f"-I{vendor}/portable/GCC/ARM_CM4_MPU", f"-I{config}"]
    # Use the compiler's actual dependency closure to flag other ports in addon reports.
    inputs = set()
    macros = defaultdict(set)
    for entry in commands:
        if entry["file"].endswith(".c"):
            args = shlex.split(entry["command"])
            pos = args.index("-o")
            del args[pos:pos + 2]
            used_macros(args, entry, macros)
            if Path(entry["file"]) not in sources:
                continue
            deps = subprocess.check_output([*args, "-MM"], cwd=entry["directory"], text=True)
            for name in shlex.split(deps.replace("\\\n", " "))[1:]:
                inputs.add((Path(entry["directory"]) / name).resolve())
    if vendor / "include/FreeRTOS.h" not in inputs:
        raise ValueError("Missing compiler dependencies")
    args = [x for x in flags if not x.startswith(("-DARCH_", "-DSAFETY_ASIL_D_PARTITION"))]
    errors = run_scan(["cppcheck", *args, "-D__ARM_FP=4", *includes], sources, out / "freertos.xml")
    counts = Counter()
    contents = {}
    blockers = []
    with (out / "freertos.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["scan", "file", "line", "column", "rule", "severity", "review", "source"])
        for origin, diagnostics in [("included", project_errors), ("kernel", errors)]:
            for error in diagnostics:
                loc = error.find("location")
                rule = error.get("id")
                if rule == "missingIncludeSystem" and error.get("msg").startswith(tuple(
                        f"Include file: <{h}.h> " for h in ("stddef", "stdint", "stdbool", "string", "stdlib"))):
                    continue
                if loc is None:
                    raise ValueError(f"Unlocated {rule} in vendor analysis")
                path = Path(loc.get("file")).resolve()
                if not path.is_relative_to(vendor):
                    if origin == "included":
                        continue
                    relative = path.relative_to(Path.cwd())
                else:
                    relative = path.relative_to(vendor)
                number = int(loc.get("line"))
                if path not in contents:
                    contents[path] = path.read_text().splitlines()
                if number < 1 or number > len(contents[path]):
                    raise ValueError(f"Invalid vendor location {relative}:{number}")
                text = contents[path][number - 1].strip()
                case = classify(path, rule, text, inputs)
                severity = error.get("severity")
                if (rule == "arrayIndexOutOfBounds" and str(relative) == "tasks.c" and
                        number == 3604 and '"IDLE"[5]' in error.get("msg") and
                        "configIDLE_TASK_NAME" in text and
                        "if( cIdleName[ xIdleTaskNameIndex ] == ( char ) 0x00 )" in contents[path][3605] and
                        contents[path][3607].strip() == "break;"):
                    case = "idle-terminator-review"
                elif severity != "style" or rule == "misra-c2012-17.2":
                    blockers.append(f"{relative}:{number} {rule}")
                counts[origin, case] += 1
                writer.writerow([origin, relative, number, loc.get("column"), rule, severity, case, text])
    lines = [f"FreeRTOS {len(sources)} C files"]
    for origin in ("included", "kernel"):
        total = sum(n for (scan, _), n in counts.items() if scan == origin)
        if not total:
            raise ValueError(f"Empty FreeRTOS {origin} report")
        lines.append(f"{origin} {total}")
        lines.extend(f"  {case} {n}" for (scan, case), n in sorted(counts.items()) if scan == origin)
    categories = review(out, macros, vendor)
    lines.append("Kernel review " + ", ".join(f"{k}={v}" for k, v in sorted(categories.items())))
    (out / "freertos-summary.txt").write_text("\n".join(lines + blockers) + "\n")
    print(*lines, sep="\n")
    if blockers:
        raise ValueError(f"FreeRTOS blocking diagnostics: {blockers}")
