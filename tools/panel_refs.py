#!/usr/bin/env python3
"""Check that every `dialog.X` an extracted QML panel uses exists on its state.

A dialog's panels reach its view-model through one typed property,
``required property SomethingState dialog``. A name that does not exist on it
is `undefined` at run time, not a build error. qmllint reports one, but not
inside a function nested in another; this reads every use, in every panel of
src/ui.

A delegate that the object it reaches into creates cannot name that type (Qt
refuses the cycle), so it holds it untyped and says what it is in a comment:
``required property var panel // ServicePanel``. Its ``panel.X`` names are
checked against that type and the QML types it is built on.

    python3 tools/panel_refs.py    # exit 1 when a panel uses one that does not exist
"""
import pathlib
import re
import sys

from _check import blank, problem_at, report, source_files

DIALOG_RE = re.compile(r'^\s{4}required property (\w+) dialog\s*$', re.M)
# Read from the text as written: the type is in a comment.
UNTYPED_RE = re.compile(r'^\s{4}required property var (\w+)\s*//\s*(\w+)\s*$', re.M)


def members(code: str) -> set[str]:
    out: set[str] = set()
    for line in code.split("\n"):
        m = re.match(r'\s{4}(?:(?:required|readonly)\s+)*property\s+(?:alias\s+)?[\w.<>]+\s+(\w+)', line)
        if m:
            out.add(m.group(1))
        m = re.match(r'\s{4}(?:function|signal)\s+(\w+)', line)
        if m:
            out.add(m.group(1))
    return out


# What every Qt Quick Item (and Rectangle) has, for a type built on one.
QT_ITEM_MEMBERS = {
    "x", "y", "z", "width", "height", "implicitWidth", "implicitHeight", "visible",
    "enabled", "opacity", "parent", "children", "focus", "activeFocus", "clip",
    "color", "radius", "border", "anchors", "mapToItem", "mapFromItem",
    "forceActiveFocus", "contains", "childAt", "state", "states",
}


def type_members(name: str, types: dict[str, str]) -> set[str]:
    """``name``'s members and those of the types under it: the QML types in
    ``types`` (src/ui's code, by type), then a Qt Quick Item's."""
    out: set[str] = set()
    while True:
        if name not in types:
            return out | QT_ITEM_MEMBERS
        out |= members(types[name])
        base = re.search(r'^([A-Z]\w*)\s*\{', types[name], re.M)
        if not base:
            return out
        name = base.group(1)


def main() -> int:
    types: dict[str, str] = {}
    panels: list[tuple[str, str, str, str, str]] = []  # path, text, code, state's type, its name
    for rel, text in source_files(["src/ui"], {".qml"}):
        code = blank(text, strings=False)
        types.setdefault(pathlib.PurePosixPath(rel).stem, code)
        m = DIALOG_RE.search(code)
        if m:
            panels.append((rel, text, code, m.group(1), "dialog"))
        panels += [(rel, text, code, m.group(2), m.group(1)) for m in UNTYPED_RE.finditer(text)]
    problems = []
    for rel, text, code, state, name in panels:
        declared = type_members(state, types)
        problems += [f"{problem_at(rel, text, m.start())} ({state} has no {m.group(1)})"
                     for m in re.finditer(rf'\b{name}\.(\w+)', code)
                     if m.group(1) not in declared]
    return report("panel references", problems)


if __name__ == "__main__":
    sys.exit(main())
