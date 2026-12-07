#!/usr/bin/env python3
"""Check that the views type an audio fade set in one place.

A fade set (fade in, fade out, overlap, and play/pause) is typed the same in
every form that edits one: an audio file's, a service's on each output, and
an output's own. js/Fades.js turns a stored set into what a form types and
back, and FadeRows lays out its lengths (docs/CODING.md, "Shared controls").
This fails on a fade length's key (``fade_in_ms``, ``fade_out_ms``,
``overlap_ms``) anywhere else in src/ui's QML and JavaScript, as a copy of
those rules would be. Comments are not read.

    python3 tools/fade_keys.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

OWNERS = {"src/ui/js/Fades.js", "src/ui/controls/FadeRows.qml"}
KEY = re.compile(r"\b(?:fade_in_ms|fade_out_ms|overlap_ms)\b")


def main() -> int:
    problems = []
    for rel, text in source_files(["src/ui"], {".qml", ".js"}, skip=OWNERS):
        lines = text.split("\n")
        for m in KEY.finditer(blank(text, strings=False)):
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (js/Fades.js or FadeRows)")
    return report("fade keys", problems)


if __name__ == "__main__":
    sys.exit(main())
