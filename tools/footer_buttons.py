#!/usr/bin/env python3
"""Check that windows and cards end in the one footer.

``FooterButtons`` is every window's and card's Cancel and accept: one look,
one width, the accept primary or, when it destroys something, red
(docs/CODING.md, "Shared controls"). This fails on, in src/ui's QML:

- an ``AppButton`` labelled ``qsTr("Cancel")`` outside FooterButtons, which
  is a footer made by hand, unless ALLOWED names its file with a reason;
- ``danger: false``, which is the default: a card says only that it
  destroys;
- an editor's footer (a ``FooterButtons`` or ``WindowShell`` in
  src/ui/editors) with a Save and no ``saveKeyScope``, so Ctrl+S would not
  save it.

ALLOWED entries that match nothing fail too. Comments are not read.

    python3 tools/footer_buttons.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files, unused

FOOTER = "src/ui/controls/FooterButtons.qml"
# File: why its Cancel is not a footer's.
ALLOWED = {
    "src/ui/settings/SettingsToolsPanel.qml": "stops an update's download, in the row that shows it",
}
BUTTON = re.compile(r"(?<![\w.])AppButton\s*\{")
CANCEL = re.compile(r'(?<![\w.])label\s*:\s*qsTr\("Cancel"\)')
DANGER_OFF = re.compile(r"^\s*danger\s*:\s*false\b", re.M)
EDITORS = "src/ui/editors/"
EDITOR_FOOTER = re.compile(r"(?<![\w.])(?:FooterButtons|WindowShell)\s*\{")
CLOSE_ONLY = re.compile(r"(?<![\w.])closeOnly\s*:\s*true\b")
SAVE_KEY = re.compile(r"(?<![\w.])saveKeyScope\s*:")
# An accept other than the default Save.
NOT_SAVE = re.compile(r'(?<![\w.])acceptLabel\s*:(?!\s*qsTr\("Save"\)\s*(?:$|;|\}))', re.M)


def own_text(code: str, kept: str, brace: int) -> str:
    """The text of the object whose ``{`` is at ``brace``, its children's
    text blanked: its braces found in ``code``, its text taken from
    ``kept``, the same text with its strings' insides kept."""
    depth, own = 0, []
    for i in range(brace, len(code)):
        c = code[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                break
        own.append(kept[i] if depth == 1 else " ")
    return "".join(own)


def main() -> int:
    problems, used = [], set()
    for rel, text in source_files(["src/ui"], {".qml"}, skip={FOOTER}):
        lines = text.split("\n")
        code = blank(text)
        kept = blank(text, strings=False)
        for m in BUTTON.finditer(code):
            if CANCEL.search(own_text(code, kept, m.end() - 1)):
                if rel in ALLOWED:
                    used.add(rel)
                    continue
                n = line_of(text, m.start())
                problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (a Cancel: use FooterButtons)")
        for m in DANGER_OFF.finditer(kept):
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (the default: leave it out)")
        if rel.startswith(EDITORS):
            for m in EDITOR_FOOTER.finditer(code):
                own = own_text(code, kept, m.end() - 1)
                if not (CLOSE_ONLY.search(own) or NOT_SAVE.search(own) or SAVE_KEY.search(own)):
                    n = line_of(text, m.start())
                    problems.append(f"{rel}:{n}: {lines[n - 1].strip()} "
                                    "(an editor's Save: give it a saveKeyScope for Ctrl+S)")
    problems += unused("footer_buttons.py", sorted(set(ALLOWED) - used))
    return report("footer buttons", problems)


if __name__ == "__main__":
    sys.exit(main())
