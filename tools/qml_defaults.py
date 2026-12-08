#!/usr/bin/env python3
"""Check that the editors' QML supplies no default of its own.

A value an editor shows comes from C++ as it paints (docs/CODING.md): the
session's maps carry every field, defaults filled in, so a view never writes
``x || 75``, ``x || "#ffd400"`` or ``x || "linear"`` - a second copy of a C++
constant, which drifts (the canvas once showed a chord gap of 0 where the
output painted 15). Only a null guard that falls back to nothing (``|| 0``,
``|| ""``, ``|| []``, ``|| ({})``) is allowed, and a function's optional
argument takes a default parameter (``function open(tab = "general")``).

    python3 tools/qml_defaults.py            # every editor (src/ui/editors)
    python3 tools/qml_defaults.py FILE.qml   # just these
"""
import os
import pathlib
import re
import sys

from _check import ROOT, blank, report, source_files

EDITORS = ["src/ui/editors"]
# ``|| <number other than 0>`` or ``|| "<anything>"``.
DEFAULT_RE = re.compile(r'\|\|\s*(?:(?!0\b)\d[\d.]*|"[^"]+")')


def shown(path: pathlib.Path) -> str:
    """``path`` from the repository's root, or as given when it is outside."""
    try:
        return path.relative_to(ROOT).as_posix()
    except ValueError:
        return os.fspath(path)


def check(rel: str, text: str) -> list[str]:
    """Each line of ``text`` (the file ``rel``) that supplies a default,
    comments left out; strings are read, as a default can be one."""
    lines = text.split("\n")
    return [f"{rel}:{n}: {lines[n - 1].strip()}"
            for n, line in enumerate(blank(text, strings=False).split("\n"), 1)
            if DEFAULT_RE.search(line)]


def main() -> int:
    files = [(shown(p), p.read_text(encoding="utf-8"))
             for p in (pathlib.Path(a).resolve() for a in sys.argv[1:])]
    if not files:
        files = list(source_files(EDITORS, {".qml"}))
    problems = [p for rel, text in files for p in check(rel, text)]
    return report("qml defaults", problems)


if __name__ == "__main__":
    sys.exit(main())
