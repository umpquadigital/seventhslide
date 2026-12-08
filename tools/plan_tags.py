#!/usr/bin/env python3
"""Check that no comment points at a plan or audit the tree does not hold.

The plan the slide editor was built from is gone, so a tag naming one of its
decisions, questions, sections or stages, or the overhaul it planned, points
at nothing; so does a tag naming another plan's section or step, or an
audit's finding. A comment says what it means itself, or names the
docs/CODING.md section that does. This fails on any such tag in src/, tests/
or tools/, unless ALLOWED says why it is right there, and on an allowance
that matches nothing.

A test case is tagged by its area (``[remote]``, ``[freeform]``), not by a
plan's stage: a Catch tag of Q, R or S and a number is a plan tag too.

    python3 tools/plan_tags.py    # exit 1 and list each one found
"""
import re
import sys

from _check import report, source_files, unused

DIRS = ("src", "tests", "tools")
SUFFIXES = {".cpp", ".hpp", ".h", ".mm", ".qml", ".js", ".mjs", ".css", ".html",
            ".py", ".txt", ".md", ".in"}
SKIP = {"node_modules", "playwright-report", "test-results"}
# A decision by number in brackets (not a word such as D3D11), a section of
# the plan, in brackets or by name, a decision or question of the plan, a
# stage in brackets, or the overhaul the plan was for; another plan's section
# by number (a section of 4.7, or a bracketed section of 6 that is not a
# call's argument) or step, and an audit's finding. None of them is written
# out here, or this file would hold one.
TAG = re.compile(
    r"\(D[0-9]+\b"
    r"|\(plan [0-9]"
    r"|\b[Pp]lan (?:D|Q)[0-9]"
    r"|\b(?i:plan(?:'s)?[\s,(]*section [0-9])"
    r"|\((?i:stage) [0-9]"
    r"|(?i:\beditor[ ]overhaul\b)"
    r"|\b4\.7's\b"
    r"|(?<![\w.])\(6\.[0-9]+(?:/6\.[0-9]+)*\)"
    r"|\bstep [0-9]+'s\b"
    r"|\bRENDER-[0-9]")

# (file, what its line says): why it is no tag.
ALLOWED: dict[tuple[str, str], str] = {
    # e.g. ("src/render/colour.cpp", "D65)"): "the CIE illuminant, not a decision",
}

# A plan's stage as a Catch tag, in a string of tags only: Q, R or S, no
# chord's letter, so not "[D7]" or "[G]Amazing".
STAGE_TAG = re.compile(r'"(?:\[[^\]"]*\])*\[[QRS][0-9]+\](?:\[[^\]"]*\])*"')


def main() -> int:
    problems = []
    used = set()
    for rel, text in source_files(DIRS, SUFFIXES, skip=SKIP):
        for n, line in enumerate(text.split("\n"), 1):
            if not (TAG.search(line) or STAGE_TAG.search(line)):
                continue
            allowed = [(f, what) for f, what in ALLOWED if f == rel and what in line]
            if allowed:
                used.update(allowed)
            else:
                problems.append(f"{rel}:{n}: {line.strip()}")
    problems += unused("plan_tags.py", [f'{f}: "{what}"' for f, what in ALLOWED
                                        if (f, what) not in used])
    return report("plan tags", problems)


if __name__ == "__main__":
    sys.exit(main())
