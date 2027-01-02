"""Cross-check the SSRS, FMEA, source paths and configured CTest inventories."""
import argparse
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
DOC = ROOT / "safety/doc"


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def records(text, prefix):
    for line in text.splitlines():
        if line.startswith("| " + prefix):
            yield [field.strip() for field in line.strip("|").split("|")]


def check(ssrs, fmea, matrix, suites):
    ids = re.findall(r"^#### (SSR-\d{3}-[A-Z]+):", ssrs, re.M)
    require(len(ids) == 27 and len(set(ids)) == 27, "Review SSRS inventory")
    fsrs = list(records(ssrs, "FSR-"))
    require(len({r[0] for r in fsrs}) == len(fsrs) == 27, "Review FSR inventory")
    upstream = set()
    for fsr, _, children in fsrs:
        links = set(children.split(", "))
        require(links <= set(ids), f"Invalid upstream link for {fsr}")
        upstream.update(links)
    require(upstream == set(ids), "Incomplete FSR mapping")
    modes = list(records(fmea, "FMEA-"))
    risks = {row[0] for row in modes}
    require(len(risks) == len(modes) == 13 and all(len(r) == 5 and all(r) for r in modes),
            "Review FMEA inventory")
    seen, linked = set(), set()
    for row in records(matrix, "SSR-"):
        require(len(row) == 6 and all(row), f"Invalid trace row {row}")
        req, _, files, tests, failures, _ = row
        require(req in ids and req not in seen, f"Invalid or duplicate {req}")
        seen.add(req)
        for source in files.split():
            path = (ROOT / source).resolve()
            require(ROOT in path.parents and path.is_file(), f"{req} missing {source}")
        for test in tests.split():
            suite = "host" if test.startswith("test_") else "arm"
            require(test.startswith(("test_", "qemu_")), f"Unknown test type {test}")
            if suite in suites:
                require(test in suites[suite], f"{req} unregistered {test}")
        linked.update(failures.split())
    require(seen == set(ids), f"Missing SSRs {set(ids)-seen}")
    require(linked == risks, f"FMEA links differ {linked ^ risks}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", type=Path)
    parser.add_argument("--arm", type=Path)
    args = parser.parse_args()
    suites = {}
    for name, path in vars(args).items():
        if path:
            data = subprocess.check_output(["ctest", "--test-dir", path, "--show-only=json-v1"])
            suites[name] = {t["name"] for t in json.loads(data)["tests"]}
    require(suites, "Specify --host and/or --arm")
    check(*[(DOC / f).read_text() for f in ("SSRS.md", "FMEA_TEMPLATE.md", "TRACEABILITY.md")], suites)
    print("27 FSRs, 27 SSRs, 13 failure modes. Checked CTest registrations:",
          {k: len(v) for k, v in suites.items()})


if __name__ == "__main__":
    main()
