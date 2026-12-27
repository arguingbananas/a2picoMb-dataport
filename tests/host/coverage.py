#!/usr/bin/env python3
"""Coverage gate for the host tests: every firmware source file they compile must keep at least the
line coverage recorded in coverage-floors.txt, and they must compile every one. Run by `make -C tests/host coverage`.

    coverage.py BUILD_DIR             check (exit status 1 if a file is below its floor)
    coverage.py BUILD_DIR --missing   check, and list the lines no test ran
    coverage.py BUILD_DIR --update    write the measured coverage as the new floors

A line counts as covered if any of the test programs ran it, so the replay test and the unit tests
add up. The floors are numbers of lines NOT run rather than percentages: adding untested lines fails
whatever the size of the file, and deleting tested ones never does. Only gcov (part of GCC) is needed.
"""
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FLOORS = os.path.join(HERE, "coverage-floors.txt")
FIRMWARE = ("mb_core/", "dataport/", "infra/net/wifi_config", "infra/ota/ota_update")    # the tests' own files and stand-ins don't count
NEEDS_CARD = {"dataport/dp_window.c"}           # PIO and DMA: tests/pio and tests/hardware test it


def measure(build):
    """{source file: {line number: ran}} over all the .gcda files in the build directory."""
    data = sorted(f for f in os.listdir(build) if f.endswith(".gcda"))
    if not data:
        sys.exit(f"no coverage data in {build}: run `make -C tests/host coverage`")
    gcov = os.environ.get("GCOV", "gcov")
    files = {}
    for name in data:
        out = subprocess.run([gcov, "--json-format", "--stdout", name], cwd=build, check=True,
                             stdout=subprocess.PIPE, text=True).stdout
        report = json.loads(out)
        for entry in report["files"]:
            path = os.path.normpath(os.path.join(report["current_working_directory"], entry["file"]))
            path = os.path.relpath(path, ROOT)
            if path.startswith(FIRMWARE):
                lines = files.setdefault(path, {})
                for line in entry["lines"]:
                    n = line["line_number"]
                    lines[n] = lines.get(n, False) or line["count"] > 0
    return files


def sources():
    """The firmware's C files that the host tests must compile."""
    found = set()
    for top in FIRMWARE:
        for folder, _, names in os.walk(os.path.join(ROOT, top)):
            found |= {os.path.relpath(os.path.join(folder, n), ROOT) for n in names if n.endswith(".c")}
    return found - NEEDS_CARD


def ranges(numbers):
    """[3, 4, 5, 9] -> '3-5, 9'"""
    runs = []
    for n in numbers:
        if runs and n == runs[-1][1] + 1:
            runs[-1][1] = n
        else:
            runs.append([n, n])
    return ", ".join(str(a) if a == b else f"{a}-{b}" for a, b in runs)


def read_floors():
    floors = {}
    with open(FLOORS) as f:
        for line in f:
            line = line.split("#")[0].split()
            if line:
                floors[line[1]] = int(line[0])
    return floors


def write_floors(files):
    with open(FLOORS) as f:
        comment = [line for line in f if line.startswith("#")]
    with open(FLOORS, "w") as f:
        f.writelines(comment)
        for path in sorted(files):
            f.write(f"{sum(not ran for ran in files[path].values()):4d}  {path}\n")


def main():
    ap = argparse.ArgumentParser(description="Check the host tests' line coverage against its floors.")
    ap.add_argument("build", help="the directory with the .gcda files")
    ap.add_argument("--missing", action="store_true", help="list the lines no test ran")
    ap.add_argument("--update", action="store_true", help="write the measured coverage as the new floors")
    args = ap.parse_args()

    files = measure(args.build)
    if args.update:
        write_floors(files)
    floors = read_floors()
    failures = []
    print("coverage: lines run by the host tests")
    for path in sorted(files):
        missing = sorted(n for n, ran in files[path].items() if not ran)
        total = len(files[path])
        allowed = floors.get(path)
        note = ""
        if allowed is None:
            note = "  NOT IN coverage-floors.txt"
            failures.append(path)
        elif len(missing) > allowed:
            note = f"  FAIL: at most {allowed} may be missing"
            failures.append(path)
        elif len(missing) < allowed:
            note = f"  (floor {allowed}: can be lowered with --update)"
        print(f"  {path:32s} {100 * (total - len(missing)) / total:5.1f}% of {total:3d}, "
              f"{len(missing):3d} not run{note}")
        if missing and (args.missing or path in failures):
            print(f"      not run: {ranges(missing)}")
    for path in sorted(set(floors) - set(files)):
        print(f"  {path}: in coverage-floors.txt, but no test program compiles it")
        failures.append(path)
    for path in sorted(sources() - set(files) - set(floors)):
        print(f"  {path}: no test program compiles it")
        failures.append(path)
    print(f"coverage: {len(files)} files, {len(failures)} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
