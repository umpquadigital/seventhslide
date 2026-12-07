#!/usr/bin/env python3
"""Check that a length of time and a list of rows to tick are the kit's.

A time kept in milliseconds and typed in seconds is a ``DurationField``,
or an audio fade's ``FadeField``; rows an import ticks are a ``TickList``
(docs/CODING.md, "Shared controls"). Each written out by hand is a copy
that drifts. This fails on, in src/ui's QML outside those controls:

- ``displayScale: 0.001``, a NumberField showing milliseconds as seconds;
- a ``CheckMark`` that leads a ``PickRow`` (``leading: CheckMark``).

Comments are not read.

    python3 tools/kit_fields.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

SECONDS = re.compile(r"(?<![\w.])displayScale\s*:\s*0?\.001\b")
TICK = re.compile(r"(?<![\w.])leading\s*:\s*CheckMark\s*\{")
OWNERS = {
    "src/ui/controls/DurationField.qml",
    "src/ui/controls/FadeField.qml",
    "src/ui/controls/TickList.qml",
}


def main() -> int:
    problems = []
    for rel, text in source_files(["src/ui"], {".qml"}, skip=OWNERS):
        lines = text.split("\n")
        code = blank(text)
        for pattern, what in ((SECONDS, "a DurationField"), (TICK, "a TickList")):
            for m in pattern.finditer(code):
                n = line_of(text, m.start())
                problems.append(f"{rel}:{n}: {lines[n - 1].strip()} ({what})")
    return report("kit fields", problems)


if __name__ == "__main__":
    sys.exit(main())
