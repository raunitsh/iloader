#!/usr/bin/env python3
"""Runs clang-tidy with the iLoader plugin over the fixtures and compares against their EXPECT markers.

Usage: selftest.py <build-dir>
"""

import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
FIXTURES = ["violations.cpp", "clean.cpp"]
DIAG = re.compile(r"^(.*?):(\d+):\d+: (?:warning|error): .* \[([^\]]+)\]$")
EXPECT = re.compile(r"//\s*EXPECT:\s*(.+)$")


def expected_for(path):
    expected = set()
    with open(path) as f:
        for number, line in enumerate(f, 1):
            match = EXPECT.search(line)
            if match:
                for check in match.group(1).split(","):
                    expected.add((number, check.strip()))
    return expected


def actual_for(path, plugin):
    command = [
        "clang-tidy",
        "--load=" + plugin,
        "--config-file=" + os.path.join(ROOT, ".clang-tidy"),
        "--header-filter=.*",
        path,
        "--",
        "-std=c++20",
        "-fno-exceptions",
        "-fno-rtti",
    ]
    result = subprocess.run(command, capture_output=True, text=True)
    actual = set()
    for line in (result.stdout + result.stderr).splitlines():
        match = DIAG.match(line)
        if not match or os.path.abspath(match.group(1)) != path:
            continue
        check = match.group(3).split(",")[0]
        if check.startswith("clang-diagnostic"):
            print("  compile error in fixture: " + line)
        actual.add((int(match.group(2)), check))
    return actual


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    plugin = os.path.join(os.path.abspath(sys.argv[1]), "tools", "lint", "libiloader-tidy.so")
    if not os.path.exists(plugin):
        print("lint plugin not built: " + plugin)
        return 1
    failed = False
    for name in FIXTURES:
        path = os.path.join(HERE, name)
        expected = expected_for(path)
        actual = actual_for(path, plugin)
        for line, check in sorted(expected - actual):
            print("  %s:%d: expected %s, but it did not fire" % (name, line, check))
            failed = True
        for line, check in sorted(actual - expected):
            print("  %s:%d: unexpected %s" % (name, line, check))
            failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
