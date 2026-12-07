#!/usr/bin/env python3
"""Check that a grouped row that is a label and its control is a SettingRow.

``SettingRow`` is a GroupRow holding one FormRow: a setting's label, its
hint, and its control at the right edge (docs/CODING.md, "Shared
controls"). The same written out by hand, ``GroupRow { FormRow { ... } }``,
is a copy of it, which drifts from it. This fails on a ``GroupRow`` in src/ui's
QML whose only child is a ``FormRow``. Comments are not read.

    python3 tools/setting_rows.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

GROUP_ROW = re.compile(r"(?<![\w.])GroupRow\s*\{")
OBJECT = re.compile(r"(?<![\w.])([A-Z][\w.]*)\s*\{")


def children(code: str, brace: int) -> list[str]:
    """The types of the objects declared directly inside the object whose
    ``{`` is at ``brace``."""
    depth, own = 0, []
    for c in code[brace:]:
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                break
        own.append(c if depth == 1 or (depth == 2 and c == "{") else " ")
    return [m.group(1) for m in OBJECT.finditer("".join(own)[1:])]


def main() -> int:
    problems = []
    for rel, text in source_files(["src/ui"], {".qml"}, skip={"src/ui/controls/SettingRow.qml"}):
        lines = text.split("\n")
        code = blank(text)
        for m in GROUP_ROW.finditer(code):
            if children(code, m.end() - 1) == ["FormRow"]:
                n = line_of(text, m.start())
                problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (a SettingRow)")
    return report("setting rows", problems)


if __name__ == "__main__":
    sys.exit(main())
