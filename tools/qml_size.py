#!/usr/bin/env python3
"""Check that no QML file grows past LIMIT lines.

A QML file holds one job a reader can keep in mind. One that does more is
split by job, into a view-model, a pane, a section or a layer of its own
(docs/CODING.md, "Module structure"). This fails on a QML file under src/
longer than LIMIT lines: its newlines, as ``wc -l`` counts them, and a last
line without one.

The files longer than that are ALLOWED at their length, and each only
shrinks: one longer than its entry fails, and so does one shorter, until its
entry is lowered to its length, so that what a split takes out cannot come
back. One no longer than LIMIT, or gone, leaves the list.

    python3 tools/qml_size.py    # exit 1 and list each file over its length
"""
from __future__ import annotations

import sys
from collections.abc import Iterable

from _check import report, source_files, unused

LIMIT = 800

# path -> lines: the files longer than LIMIT.
ALLOWED = {
    "src/ui/editors/slide/SlideEditState.qml": 1004,
    "src/ui/editors/slide/SlideStage.qml": 1023,
    "src/ui/editors/song/SongEditState.qml": 1174,
    "src/ui/operator/ControllerWell.qml": 834,
    "src/ui/operator/ServicePanel.qml": 857,
    "src/ui/settings/AppSettingsDialog.qml": 869,
}


def lines_in(text: str) -> int:
    """The lines of ``text``, as ``wc -l`` counts them, with a last line
    that has no newline counted too."""
    return text.count("\n") + (1 if text and not text.endswith("\n") else 0)


def problems_in(files: Iterable[tuple[str, str]], allowed: dict[str, int],
                limit: int = LIMIT) -> list[str]:
    """What is wrong with ``files`` (each path and text) against ``allowed``
    (path -> lines) and ``limit``."""
    problems = []
    seen = set()
    for rel, text in files:
        n = lines_in(text)
        if rel not in allowed:
            if n > limit:
                problems.append(f"{rel}: {n} lines, over {limit}: split it by job")
            continue
        seen.add(rel)
        if n <= limit:
            problems.append(f"tools/qml_size.py: {rel} is {n} lines, within {limit}: "
                            "remove it from ALLOWED")
        elif n > allowed[rel]:
            problems.append(f"{rel}: {n} lines, past the {allowed[rel]} ALLOWED gives it: "
                            "split it by job")
        elif n < allowed[rel]:
            problems.append(f"tools/qml_size.py: {rel} is {n} lines: lower its entry in "
                            f"ALLOWED from {allowed[rel]} to {n}")
    return problems + unused("qml_size.py", sorted(set(allowed) - seen))


def main() -> int:
    return report("QML file sizes", problems_in(source_files(["src"], {".qml"}), ALLOWED))


if __name__ == "__main__":
    sys.exit(main())
