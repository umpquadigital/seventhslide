#!/usr/bin/env python3
"""Check that every icon-only button says what it does.

A button with a glyph and no label shows the operator only the glyph, and
tells accessibility tools nothing. ``AppButton.hint`` is the words for it:
the tip shown while the pointer rests on the button, and its accessible name
(docs/CODING.md, "Shared controls"). This fails on a button in src/ui's QML,
an AppButton or any type built on one, that sets ``icon:`` or
``iconSource:`` and neither ``label:`` nor ``hint:``. The types built on
AppButton are found from each file's root object and each inline
``component X: Y``. ALLOWED lists the few buttons, each by its file and
its ``id``, whose glyph is all there is to say; an entry that matches nothing
fails too. Comments are not read.

    python3 tools/button_hints.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files, unused

BASE = "AppButton"
# (file, the button's id): why its glyph says it all.
ALLOWED = {
    ("src/ui/controls/IconPickerButton.qml", "choice"):
        "a cell of the icon grid: the glyph is the choice itself, and glyphs have no names in words",
}
COMPONENT = re.compile(r"\bcomponent\s+(\w+)\s*:\s*([\w.]+)\s*\{")
OBJECT = re.compile(r"(?<![\w.])([A-Z]\w*)\s*\{")
ROOT = re.compile(r"^\s*([A-Z]\w*)\s*\{", re.M)
SETS = re.compile(r"(?<![\w.])(icon|iconSource|label|hint)\s*:")
ID = re.compile(r"\bid\s*:\s*(\w+)")


def own_text(code: str, brace: int) -> str:
    """The text of the object whose ``{`` is at ``brace``, its children's
    lines blanked: what it sets itself."""
    depth, own = 0, []
    for c in code[brace:]:
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                break
        own.append(c if depth == 1 else " ")
    return "".join(own)


def main() -> int:
    texts = dict(source_files(["src/ui"], {".qml"}))
    files = {rel: blank(text) for rel, text in texts.items()}
    # A file's type is its file name; it is a button when its root object is.
    roots = {}
    for rel, code in files.items():
        m = ROOT.search(code)
        if m:
            roots[rel] = (rel.rsplit("/", 1)[-1][:-4], m.group(1), m.start(1))
    buttons = {BASE}
    grew = True
    while grew:
        grew = False
        for name, base, _ in roots.values():
            if base in buttons and name not in buttons:
                buttons.add(name)
                grew = True
        for code in files.values():
            for m in COMPONENT.finditer(code):
                if m.group(2).split(".")[-1] in buttons and m.group(1) not in buttons:
                    buttons.add(m.group(1))
                    grew = True

    problems = []
    used = set()
    for rel, code in files.items():
        root_at = roots[rel][2] if rel in roots else -1
        definitions = {m.start(2) for m in COMPONENT.finditer(code)}
        for m in OBJECT.finditer(code):
            if m.group(1) not in buttons or m.start(1) == root_at:
                continue
            # ``component X: AppButton {`` defines a type; its uses are checked.
            if m.start(1) in definitions:
                continue
            own = own_text(code, m.end() - 1)
            sets = {s.group(1) for s in SETS.finditer(own)}
            if sets & {"icon", "iconSource"} and not sets & {"label", "hint"}:
                named = ID.search(own)
                button = (rel, named.group(1) if named else "")
                if button in ALLOWED:
                    used.add(button)
                    continue
                n = line_of(code, m.start())
                problems.append(f"{rel}:{n}: {texts[rel].split(chr(10))[n - 1].strip()} "
                                "(an icon-only button: give it a hint)")
    problems += unused("button_hints.py", [f"{f}: {i}" for f, i in sorted(set(ALLOWED) - used)])
    return report("button hints", problems)


if __name__ == "__main__":
    sys.exit(main())
