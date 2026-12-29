#!/usr/bin/env python3
"""Compares the sources that the Makefile and CMake compile for the editor.

Usage: cmake/check-sources.py [build directory, default build/debug]
Run it after merging from upstream, which only changes the Makefile. Nothing is built.
"""
import json
import os
import re
import subprocess
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
build = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "build", "debug"))
source = re.compile(r"(?:^|\s)(\S+\.(?:cpp|cc|c))\s.*\s-c\s")

make = subprocess.run(
    ["make", "-n", "-B", "binaries-radiant", "ri-smoke", "ui-test", "ui-demo", "shell-test", "gfx-test",
     "DEPENDENCIES_CHECK=off"],
    cwd=root, capture_output=True, text=True)
if make.returncode != 0:
    sys.exit("make -n failed:\n" + make.stderr)
in_make = {os.path.normpath(m[1]) for m in map(source.search, make.stdout.splitlines()) if m}

with open(os.path.join(build, "compile_commands.json")) as f:
    in_cmake = {os.path.relpath(os.path.realpath(os.path.join(c["directory"], c["file"])), os.path.realpath(root))
                for c in json.load(f)}
in_cmake = {p for p in in_cmake if not p.startswith("tools" + os.sep) and not p.endswith(".rc")}

if not in_make or not in_cmake:
    sys.exit("found no compile commands")
for path in sorted(in_make - in_cmake):
    print("only in the Makefile:", path)
for path in sorted(in_cmake - in_make):
    print("only in CMake:", path)
if in_make != in_cmake:
    sys.exit(1)
print(f"the Makefile and CMake compile the same {len(in_make)} files")
