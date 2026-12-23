#!/usr/bin/env python3
"""Check that the editors' QML supplies no default of its own.

A value an editor shows comes from C++ as it paints (docs/CODING.md): the
session's maps carry every field, defaults filled in, so a view never writes
``x || 75``, ``x || "#ffd400"`` or ``x || "linear"`` - a second copy of a C++
constant, which drifts (the canvas once showed a chord gap of 0 where the
output painted 15). Only a null guard that falls back to nothing (``|| 0``,
``|| ""``, ``|| []``, ``|| ({})``) is allowed, and a function's optional
argument takes a default parameter (``function open(tab = "general")``).

    python3 tools/qml_defaults.py    # exit 1 and list each one in src/ui/editors
"""
import re
import sys

from _check import blank, report, source_files

EDITORS = ["src/ui/editors"]
# ``|| <number other than 0>`` or ``|| "<anything>"``.
DEFAULT_RE = re.compile(r'\|\|\s*(?:(?!0\b)\d[\d.]*|"[^"]+")')


def check(rel: str, text: str) -> list[str]:
    """Each line of ``text`` (the file ``rel``) that supplies a default,
    comments left out; strings are read, as a default can be one."""
    lines = text.split("\n")
    return [f"{rel}:{n}: {lines[n - 1].strip()}"
            for n, line in enumerate(blank(text, strings=False).split("\n"), 1)
            if DEFAULT_RE.search(line)]


def main() -> int:
    problems = [p for rel, text in source_files(EDITORS, {".qml"}) for p in check(rel, text)]
    return report("qml defaults", problems)


if __name__ == "__main__":
    sys.exit(main())
