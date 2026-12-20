#!/usr/bin/env python3
"""Check that a shared control which takes a click says what it is.

A screen reader knows a control only by its ``Accessible.role`` and name, and
a control that is drawn and clicked has none of its own (docs/CODING.md). This
fails on a file in src/ui/controls whose ``MouseArea`` or ``TapHandler`` has an
``onClicked`` or ``onTapped`` and which neither sets an ``Accessible.role`` nor
has a ``RowKeys``, which sets a row's. ALLOWED lists the few whose click is not
a control's, with why; an entry that matches nothing fails too. Comments are
not read.

    python3 tools/control_roles.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files, unused

ALLOWED = {
    "src/ui/controls/DialogTextArea.qml":
        "a click on a field's empty space puts the caret in it",
    "src/ui/controls/ModalScrim.qml":
        "the dim round a dialog: Escape and its Cancel close it",
    "src/ui/controls/TagField.qml":
        "a click on a field's empty space puts the caret in it",
}

AREA = re.compile(r"\b(?:MouseArea|TapHandler)\s*\{")
CLICK = re.compile(r"\bon(?:Clicked|Tapped)\s*:")
ROLE = re.compile(r"\bAccessible\.role\s*:|\bRowKeys\s*\{")


def body(code: str, brace: int) -> str:
    """The text of the object whose ``{`` is at ``brace`` in ``code``."""
    depth = 0
    for at in range(brace, len(code)):
        depth += {"{": 1, "}": -1}.get(code[at], 0)
        if depth == 0:
            return code[brace:at]
    return code[brace:]


def main() -> int:
    problems = []
    used = set()
    for rel, text in source_files(["src/ui/controls"], {".qml"}):
        code = blank(text)
        clicks = [m for m in AREA.finditer(code) if CLICK.search(body(code, m.end() - 1))]
        if not clicks or ROLE.search(code):
            continue
        if rel in ALLOWED:
            used.add(rel)
            continue
        n = line_of(text, clicks[0].start())
        problems.append(f"{rel}:{n}: takes a click and sets no Accessible.role")
    problems += unused("control_roles.py", sorted(set(ALLOWED) - used))
    return report("control roles", problems)


if __name__ == "__main__":
    sys.exit(main())
