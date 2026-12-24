#!/usr/bin/env python3
"""Check that every icon-only button says what it does.

A button with a glyph and no label shows the operator only the glyph, and
tells accessibility tools nothing. ``AppButton.hint`` is the words for it: the
tip shown while the pointer rests on the button, and its accessible name. This
fails on a button in src/ui's QML, an AppButton or any type built on one, that
sets ``icon:`` or ``iconSource:`` and neither ``label:`` nor ``hint:``. The
types built on AppButton are found from each file's root object and each
inline ``component X: Y``. ALLOWED lists the few buttons, each by its file and
its ``id``, whose glyph is all there is to say; an entry that matches nothing
fails too. Comments are not read.

    python3 tools/button_hints.py    # exit 1 and list each one found
"""
import re
import sys

from _check import ROOT_OBJECT, blank, built_on, own_text, problem_at, report, source_files, unused

BASE = "AppButton"
# (file, the button's id): why its glyph says it all.
ALLOWED = {
    ("src/ui/controls/IconGridMenu.qml", "choice"):
        "a cell of the icon grid: the glyph is the choice itself, and glyphs have no names in words",
}
COMPONENT = re.compile(r"\bcomponent\s+(\w+)\s*:\s*([\w.]+)\s*\{")
OBJECT = re.compile(r"(?<![\w.])([A-Z]\w*)\s*\{")
SETS = re.compile(r"(?<![\w.])(icon|iconSource|label|hint)\s*:")
ID = re.compile(r"\bid\s*:\s*(\w+)")


def main() -> int:
    texts = dict(source_files(["src/ui"], {".qml"}))
    files = {rel: blank(text) for rel, text in texts.items()}
    # Each type, named as its file or an inline component, and the type it is built on.
    bases, root_at = [], {}
    for rel, code in files.items():
        m = ROOT_OBJECT.search(code)
        if m:
            bases.append((rel.rsplit("/", 1)[-1][:-4], m.group(1)))
            root_at[rel] = m.start(1)
        bases += [(c.group(1), c.group(2).split(".")[-1]) for c in COMPONENT.finditer(code)]
    buttons = built_on(bases, {BASE})

    problems = []
    used = set()
    for rel, code in files.items():
        definitions = {m.start(2) for m in COMPONENT.finditer(code)}
        for m in OBJECT.finditer(code):
            if m.group(1) not in buttons or m.start(1) == root_at.get(rel):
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
                problems.append(f"{problem_at(rel, texts[rel], m.start())} (an icon-only button: give it a hint)")
    problems += unused("button_hints.py", [f"{f}: {i}" for f, i in sorted(set(ALLOWED) - used)])
    return report("button hints", problems)


if __name__ == "__main__":
    sys.exit(main())
