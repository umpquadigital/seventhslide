#!/usr/bin/env python3
"""Check that a press becomes a drag at Style's distance, not one of its own.

Every drag in the views starts once the pointer has moved ``Style.dragStart``
from the press (a library row, twice that: ``LibraryTab.dragThreshold``), so lists and panels pick a row up alike
(docs/CODING.md, "Shared interaction"). This fails on a press distance (a
``Math.abs(...)`` of a press or pointer position, or a ``dx * dx + dy *
dy``) compared, with ``>`` or ``>=``, against a number written in src/ui's
QML. Comments are not read.

    python3 tools/drag_threshold.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

# A press distance: from where the press was (``pressY``, ``mouse.x``), or a
# squared one.
DISTANCE = re.compile(
    r"(?:Math\.abs\((?=[^()]*(?:press|mouse))[^()]*\)"
    r"|\bdx\s*\*\s*dx\s*\+\s*dy\s*\*\s*dy\)?)"
    r"\s*>=?\s*\d", re.I)


def main() -> int:
    problems = []
    for rel, text in source_files(["src/ui"], {".qml"}):
        lines = text.split("\n")
        for m in DISTANCE.finditer(blank(text)):
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (Style.dragStart)")
    return report("drag thresholds", problems)


if __name__ == "__main__":
    sys.exit(main())
