#!/usr/bin/env python3
"""Check that each test a test preset leaves out by name is a test.

A test preset in CMakePresets.json may leave tests out by name
(``filter.exclude.name``), each named whole: ``^(one name|another)$``. A name
that is no test's leaves nothing out, and the test it meant, renamed, runs
where it cannot pass; so each must be the name of a test case in tests/,
written out as it is: no character a pattern reads otherwise, which could
leave out more than it names.

    python3 tools/excluded_tests.py    # exit 1 and list each name that is no test's
"""
from __future__ import annotations

import json
import re
import sys

from _check import ROOT, source_files

# A test case's name: the string literals after TEST_CASE(, joined as C++
# joins them.
NAME = re.compile(r'\bTEST_CASE\s*\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)')
LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')


def test_names() -> set[str]:
    names: set[str] = set()
    for _, text in source_files(["tests"], [".cpp"]):
        for match in NAME.finditer(text):
            names.add("".join(LITERAL.findall(match.group(1))).replace('\\"', '"').replace("\\\\", "\\"))
    return names


def main() -> int:
    presets = json.loads((ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
    names = test_names()
    failed = False
    for preset in presets.get("testPresets", []):
        pattern = preset.get("filter", {}).get("exclude", {}).get("name")
        if pattern is None:
            continue
        whole = re.fullmatch(r"\^\((.*)\)\$", pattern)
        if not whole:
            failed = True
            print(f"{preset['name']}: leaves tests out by a pattern, not by whole names: {pattern}")
            continue
        for name in whole.group(1).split("|"):
            if set(name) & set(".^$*+?()[]{}\\"):
                failed = True
                print(f"{preset['name']}: leaves out \"{name}\", which is a pattern, not a name written out")
            elif name not in names:
                failed = True
                print(f"{preset['name']}: leaves out \"{name}\", which is no test's name")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
