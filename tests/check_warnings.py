#!/usr/bin/env python3
"""Fail on compiler warnings in this project's code that aren't in tests/warnings-baseline.txt.

CI builds every firmware variant with -Wall -Wextra (through CFLAGS, which CMake adds to the SDK's
own flags) and runs this on the build log. Warnings in the Pico SDK and fetched libraries (_deps)
are ignored (the SDK found by PICO_SDK_PATH, or a directory named pico-sdk); any other line that mentions a warning but can't be placed fails the check, so a
change in the build's output can't make it pass quietly. The baseline lists the warnings a2picoMb's own code already has, as "file: message"
(line numbers left out, so moving code doesn't matter); remove a line when upstream fixes it.
  python3 tests/check_warnings.py BUILD.log [BUILD.log ...]
"""
import os
import re
import sys

if sys.version_info < (3, 8):
    sys.exit("check_warnings.py needs Python 3.8 or newer")

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
WARN = re.compile(r"^(?P<file>[^:\s][^:]*):\d+(?::\d+)?: warning: (?P<msg>.*)$")
ANY_WARNING = re.compile(r"\bwarning\b", re.IGNORECASE)
# Lines that mention "warning" without being one: echoed compiler commands (-Wall ...), "N warnings
# generated", quoted source lines. Never applied to a line with "warning:" in it: that is a warning
# from some tool (cc1, ld, lto-wrapper), and if WARN can't place it, it fails the check.
NOT_A_WARNING = re.compile(r"-W[a-z]|\bwarnings? generated\b|^\s*\d+ \|")
# The Pico SDK: wherever PICO_SDK_PATH points, or any directory named pico-sdk.
SDK = os.path.normpath(os.environ["PICO_SDK_PATH"]) + os.sep if os.environ.get("PICO_SDK_PATH") else None


def classify(log):
    """Sort a build log's warning lines into (project warnings, unplaced lines). Warnings in the Pico
    SDK and fetched libraries are dropped; a line that mentions a warning but can't be placed is
    returned too, so a change in the build's output format fails loudly instead of passing."""
    found, unplaced = set(), []
    for line in log.splitlines():
        m = WARN.match(line)
        if not m:
            if (ANY_WARNING.search(line) and ("warning:" in line or not NOT_A_WARNING.search(line))
                    and not line.startswith(("In file included", " "))):
                unplaced.append(line)
            continue
        path = m["file"]
        if not os.path.isabs(path):
            path = os.path.join(ROOT, path)
        path = os.path.normpath(path)
        if "/pico-sdk/" in path or "/_deps/" in path or (SDK and path.startswith(SDK)):
            continue
        if not path.startswith(ROOT + os.sep):
            unplaced.append(line)
            continue
        found.add("%s: %s" % (os.path.relpath(path, ROOT), m["msg"]))
    return found, unplaced


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    with open(os.path.join(HERE, "warnings-baseline.txt")) as f:
        baseline = {l.strip() for l in f if l.strip() and not l.startswith("#")}
    found, unplaced = set(), []
    for path in sys.argv[1:]:
        with open(path, errors="replace") as f:
            f_found, f_unplaced = classify(f.read())
        found |= f_found
        unplaced += f_unplaced
    new = sorted(found - baseline)
    for w in new:
        print("NEW WARNING: " + w)
    for line in unplaced:
        print("UNPLACED WARNING LINE (neither this project's code nor a library's): " + line)
    print("%d project warning(s): %d in the baseline, %d new; %d unplaced line(s)" % (
        len(found), len(found & baseline), len(new), len(unplaced)))
    sys.exit(1 if new or unplaced else 0)


if __name__ == "__main__":
    main()
