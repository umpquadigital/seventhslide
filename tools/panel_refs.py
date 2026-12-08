#!/usr/bin/env python3
"""Check that every `dialog.X` an extracted QML panel uses exists on its state.

A dialog's panels reach its view-model through one typed property,
``required property SomethingState dialog``. QML resolves the names used on it
lazily, so a name that does not exist is `undefined` at runtime, not a build
error - this is the check that catches it, for every panel in src/ui.

A delegate that the object it reaches into creates cannot name that type (Qt
refuses the cycle), so it holds it untyped and says what it is in a comment:
``required property var browser // MediaBrowser``. Its ``browser.X`` names are
checked against that type and the QML types it is built on.

    python3 tools/panel_refs.py                 # every panel with a typed `dialog`
    python3 tools/panel_refs.py PANEL.qml ...   # just these
"""
import pathlib
import re
import sys

from _check import blank, source_files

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


def code(text: str) -> str:
    """``text`` without its comments; strings stay."""
    return blank(text, strings=False)


def main() -> int:
    types: dict[str, str] = {}
    every: list[tuple[str, str]] = []
    for rel, text in source_files(["src/ui"], {".qml"}):
        types.setdefault(pathlib.PurePosixPath(rel).stem, code(text))
        every.append((rel, text))
    given = [(p, pathlib.Path(p).read_text(encoding="utf-8")) for p in sys.argv[1:]]
    by_state: dict[tuple[str, str], list[tuple[str, str]]] = {}
    for path, text in given or every:
        panel_code = code(text)
        panel = (pathlib.PurePath(path).name, panel_code)
        m = DIALOG_RE.search(panel_code)
        if m:
            by_state.setdefault((m.group(1), "dialog"), []).append(panel)
        for m in UNTYPED_RE.finditer(text):
            by_state.setdefault((m.group(2), m.group(1)), []).append(panel)
    bad = 0
    for (state, name), users in sorted(by_state.items()):
        print(f"== {state}")
        bad += check(type_members(state, types), name, users)
    return 1 if bad else 0


def check(declared: set[str], name: str, panels: list[tuple[str, str]]) -> int:
    """Each panel's (file name, code) uses of ``name``, against ``declared``."""
    bad = 0
    for panel, panel_code in panels:
        used = set(re.findall(rf'\b{name}\.(\w+)', panel_code))
        missing = sorted(u for u in used if u not in declared)
        print(f"{panel:32} uses {len(used):3}  missing: {missing or 'none'}")
        bad += len(missing)
    print("OK" if not bad else f"{bad} unresolved reference(s)")
    return 1 if bad else 0


if __name__ == "__main__":
    raise SystemExit(main())
