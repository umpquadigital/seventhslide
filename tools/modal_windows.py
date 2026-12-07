#!/usr/bin/env python3
"""Check that every window over the app's own is a ModalWindow.

``ModalWindow`` is a window's frame: the scrim, the keys while it is open
and their return when it closes, Escape, and the discard confirm
(docs/CODING.md, "Shared controls"). A window that makes its own drifts
from the rest, and one that is not a focus scope loses its keys to what
opens inside it. This fails on, in src/ui's QML:

- a file with a ``WindowShell`` whose root is not a ``ModalWindow``;
- an item put on the window's own content item
  (``Window.window.contentItem``) outside ModalWindow.qml, unless ALLOWED
  names its file with a reason;
- a window's width or height, or a card's ``cardWidth`` in a file with an
  AppDialog, written as a number: Style's sizes keep windows and cards to a
  few widths.

ALLOWED entries that match nothing fail too. Comments are not read.

    python3 tools/modal_windows.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files, unused

BASE = "src/ui/controls/ModalWindow.qml"
# File: why it covers the window itself.
ALLOWED = {
    "src/ui/dialogs/AppDialog.qml": "a card: a message or a question over whatever asked it",
    "src/ui/controls/ColorPicker.qml": "the colour sheet, a card over the field it edits",
    "src/ui/editors/slide/SlideEditorWindow.qml": "the slide editor fills the window with no scrim, "
                                                  "and its stage margin is a click of its own",
    "src/ui/operator/ServicePanel.qml": "a dragged row's ghost, over every panel",
}
SHELL = re.compile(r"(?<![\w.])WindowShell\s*\{")
ROOT = re.compile(r"^\s*([A-Z]\w*)\s*\{", re.M)
COVER = re.compile(r"Window\.window\.contentItem")
WINDOW_SIZE = re.compile(r"^\s*(?:width|height)\s*:\s*Math\.min\(\s*\d", re.M)
CARD = re.compile(r"(?<![\w.])App(?:Prompt)?Dialog\s*\{")
CARD_WIDTH = re.compile(r"^\s*cardWidth\s*:\s*\d", re.M)


def main() -> int:
    problems, used = [], set()
    for rel, text in source_files(["src/ui"], {".qml"}, skip={BASE}):
        lines = text.split("\n")
        code = blank(text)
        root = ROOT.search(code)
        if SHELL.search(code) and root and root.group(1) != "ModalWindow":
            n = line_of(text, root.start(1))
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (a window: make it a ModalWindow)")
        for m in COVER.finditer(code):
            if rel in ALLOWED:
                used.add(rel)
                continue
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (covers the window: a ModalWindow)")
        sizes = list(WINDOW_SIZE.finditer(code)) if SHELL.search(code) else []
        if CARD.search(code):
            sizes += CARD_WIDTH.finditer(code)
        for m in sizes:
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (a size: take Style's)")
    problems += unused("modal_windows.py", sorted(set(ALLOWED) - used))
    return report("modal windows", problems)


if __name__ == "__main__":
    sys.exit(main())
