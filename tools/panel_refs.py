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

A file has what the QML type at its root declares, so either property may be
declared there, where ``dialog`` may also be ``readonly``.

    python3 tools/panel_refs.py    # exit 1 when a panel uses one that does not exist
"""
import pathlib
import re
import sys

from _check import ROOT_OBJECT, blank, problem_at, report, source_files

DIALOG_RE = re.compile(r'^\s{4}(?:required|readonly) property (\w+) dialog\b', re.M)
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


def with_bases(name: str, types: dict[str, str]) -> str:
    """The text of ``name`` and of the QML types under it that are in
    ``types`` (src/ui's files, by type)."""
    out = ""
    while name in types:
        out += types[name]
        base = ROOT_OBJECT.search(types[name])
        name = base.group(1) if base else ""
    return out


def code_of(text: str) -> str:
    return blank(text, strings=False)


def main() -> int:
    files = list(source_files(["src/ui"], {".qml"}))
    types = {pathlib.PurePosixPath(rel).stem: text for rel, text in files}
    panels: list[tuple[str, str, str, str]] = []  # path, text, state's type, its name
    for rel, text in files:
        declared = with_bases(pathlib.PurePosixPath(rel).stem, types)
        m = DIALOG_RE.search(code_of(declared))
        if m:
            panels.append((rel, text, m.group(1), "dialog"))
        panels += [(rel, text, m.group(2), m.group(1)) for m in UNTYPED_RE.finditer(declared)]
    problems = []
    for rel, text, state, name in panels:
        has = members(code_of(with_bases(state, types))) | QT_ITEM_MEMBERS
        problems += [f"{problem_at(rel, text, m.start())} ({state} has no {m.group(1)})"
                     for m in re.finditer(rf'\b{name}\.(\w+)', code_of(text))
                     if m.group(1) not in has]
    return report("panel references", problems)


if __name__ == "__main__":
    sys.exit(main())
