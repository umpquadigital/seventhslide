#!/usr/bin/env python3
"""Check that a view types into the control kit's fields, not one of its own.

A text field a window types into is a ``DialogField``, or a kit control built
on one (src/ui/controls), so every field has one height, one face and one
focus edge (docs/CODING.md); several lines are a ``DialogTextArea``. A view
that makes its own from a bare ``TextInput { ... }``, an editable
``TextEdit { ... }``, or Qt Quick Controls' ``TextField`` or ``TextArea``,
is a copy of those, which drifts from them. This fails on one of those in
src/ui's QML outside src/ui/controls. ALLOWED lists the few
fields, each by its file and its ``id``, that have a part of their own that
no control has; a second field in one of those files fails, and an entry
that matches nothing fails too. Comments are not read.

    python3 tools/text_fields.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files, unused

CONTROLS = "src/ui/controls/"
# (file, the field's id): why the field is its own.
ALLOWED = {
    ("src/ui/operator/LibraryPanel.qml", "libSearchInput"):
        "the library's search: its glyph and clear button, and keys each tab answers",
    ("src/ui/operator/ControllerAddressBar.qml", "address"):
        "the browser's address bar: its globe, a whole-address first click, a refusal's edge",
    ("src/ui/editors/slide/SlideSorter.qml", "cueRenameInput"):
        "a cue renamed in place on its row, in the row's ink, with no field face",
    ("src/ui/editors/slide/SlideStage.qml", "stageEdit"):
        "a box's words typed on the slide, in the box's own font and place",
    ("src/ui/editors/song/SongVerseEditor.qml", "selectedEdit"):
        "a verse typed in its card, chords and all, in the lyrics' own look",
    ("src/ui/editors/song/SongLyricsPanel.qml", "rawLyricsEdit"):
        "the song's whole text as written, in the code font, line by line",
}

FIELD = re.compile(r"\b(?:TextInput|TextEdit|TextField|TextArea)\s*\{")
ID = re.compile(r"\bid\s*:\s*(\w+)")
READ_ONLY = re.compile(r"\breadOnly\s*:\s*true\b")


def own_lines(code: str, brace: int) -> str:
    """The text of the object whose ``{`` is at ``brace`` in ``code``, its
    children's blanked."""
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
    problems = []
    used = set()
    for rel, text in source_files(["src/ui"], {".qml"}):
        if rel.startswith(CONTROLS):
            continue
        lines = text.split("\n")
        code = blank(text)
        for m in FIELD.finditer(code):
            own = own_lines(code, m.end() - 1)
            if READ_ONLY.search(own):
                continue
            found = ID.search(own)
            field = (rel, found.group(1) if found else "")
            if field in ALLOWED:
                used.add(field)
                continue
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (a DialogField, or a control built on one)")
    problems += unused("text_fields.py", [f"{f}: {i}" for f, i in sorted(set(ALLOWED) - used)])
    return report("text fields", problems)


if __name__ == "__main__":
    sys.exit(main())
