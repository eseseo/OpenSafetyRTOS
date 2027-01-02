"""Review tripwires for SSR-002/003. Source inventory, not a binary proof."""
import argparse
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
EXPECTED = {
    "watchdog_configure": ["WDG_LOCK = WDG_UNLOCK;", "WDG_LOAD = load;",
                           "WDG_CTRL = 3U;", "WDG_LOCK = 1U;"],
    "mps2_watchdog_kick": ["WDG_LOCK = WDG_UNLOCK;", "WDG_CLEAR = 1U;", "WDG_LOCK = 1U;"],
}


def check_budget(period, kick, wcrt, timeout, ftti):
    if min(period, kick, wcrt, timeout, ftti) <= 0:
        raise ValueError("All bounds must be positive microseconds")
    if 2 * kick > period or not 3 * wcrt <= timeout <= ftti:
        raise ValueError("SSR-002 timing limits violated")


def inventory(source):
    functions = re.findall(r"^(?:static )?\w+ (\w+)\([^;{}]*\)\s*\{(.*?)^\}", source, re.M | re.S)
    writes = {}
    for name, body in functions:
        for line in body.splitlines():
            if re.search(r"\bWDG_\w+\s*(?:[+*/&|^<>%-]*=(?!=)|\+\+|--)", line):
                writes.setdefault(name, []).append(line.split("/*")[0].strip())
    if writes != EXPECTED:
        raise ValueError(f"Review watchdog writes {writes}")
    return writes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--budget-us", type=int, nargs=5,
                        metavar=("PERIOD", "KICK_MAX", "WCRT", "TIMEOUT", "FTTI"))
    args = parser.parse_args()
    if args.budget_us:
        check_budget(*args.budget_us)
        print("SSR-002 supplied bounds satisfy both inequalities")
    else:
        print("SSR-002 product timing inputs absent, budget unverified")
    io = ROOT / "hal/mps2/safety_io.c"
    for folder in ("hal/mps2", "kernel/safety", "arch/arm-cortex-m"):
        for path in (ROOT / folder).rglob("*"):
            if path.suffix.lower() not in {".c", ".h", ".s"}:
                continue
            text = path.read_text()
            if re.search(r"\b\w*(?:watchdog|wdg)_disable\b", text, re.I):
                raise ValueError(f"Review disable API in {path}")
            if path != io and re.search(r"0x40008[0-9a-f]{3}|\bWDG_(LOAD|CTRL|CLEAR|LOCK)\b", text, re.I):
                raise ValueError(f"Review additional watchdog access in {path}")
    print("SSR-003 direct AN386 register assignments", inventory(io.read_text()))


if __name__ == "__main__":
    main()
