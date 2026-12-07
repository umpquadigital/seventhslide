#!/usr/bin/env python3
"""Check that a statement run in a loop is prepared once, before it.

docs/CODING.md ("Database statements and schema"): a statement that runs once
for each row of a loop is prepared once (``prepare``) and run with each row's
values (``exec`` on the prepared query). This fails on a call that prepares a
statement inside the body of a ``for``, ``while`` or ``do`` loop in
src/core/db: ``prepare(``, ``prepare_forward_only(``, the one-statement
``exec(db, ...)``, and ``next_order(`` (``NextOrder`` is prepared once).

A loop over a list of tables named for them (``k_item_data_tables``) runs a
different statement for each and is not one. Nor is a loop over a few
tables named in place, or one that runs a statement a few times by design;
ALLOWED names those, by file and by what the call says it does (its last
argument), and says why. The check sees only calls written in the loop: a function a loop
calls that prepares its own statement is for the tests' ``statements_prepared``
counts to hold.

    python3 tools/db_loop_statements.py    # exit 1 and list each one found
"""
from __future__ import annotations

import re
import sys

from _check import blank, line_of, report, source_files, unused

LOOP = re.compile(r"\b(?:for|while)\s*\(|\bdo\s*\{")
CALL = re.compile(r"\b(?:prepare|prepare_forward_only|next_order)\s*\(|\bexec\s*\(\s*\*?(?:db_?|database)\b\s*[,)]")

# "<file>: <what>" for each call allowed in a loop, and why.
ALLOWED = {
    'src/core/db/list_order.cpp: "list orders"':
        "insert_orders reads the list again once, after spacing it out",
    'src/core/db/signage_repository.cpp: "forget a signage machine"':
        "one statement for each of the machine's tables",
    'src/core/db/signage_repository.cpp: "remove a machine\'s destination"':
        "one statement for each of the destination's tables",
}

# The header of a range-for over a list of tables named for them.
OVER_TABLES = re.compile(r":\s*\w*_tables\s*$")

# Files this check leaves to their owners: the sync thread's.
SKIP = ("sync_",)


def closing(code: str, start: int, open_c: str, close_c: str) -> int:
    """The position just past the ``close_c`` that matches the ``open_c`` at ``start``."""
    depth = 0
    for i in range(start, len(code)):
        if code[i] == open_c:
            depth += 1
        elif code[i] == close_c:
            depth -= 1
            if depth == 0:
                return i + 1
    return len(code)


def bodies(code: str) -> list[tuple[int, int, str]]:
    """Each loop's body, ``[begin, end)``, and its header (what it loops over)."""
    out = []
    for m in LOOP.finditer(code):
        if m.group(0).startswith("do"):
            brace = m.end() - 1
            out.append((brace, closing(code, brace, "{", "}"), ""))
            continue
        head_end = closing(code, m.end() - 1, "(", ")")
        header = code[m.end():head_end - 1]
        rest = head_end
        while rest < len(code) and code[rest].isspace():
            rest += 1
        if rest < len(code) and code[rest] == ";":
            continue  # the while of a do loop, or an empty body
        if rest < len(code) and code[rest] == "{":
            out.append((rest, closing(code, rest, "{", "}"), header))
        else:
            out.append((rest, code.find(";", rest) + 1, header))
    return out


def last_argument(text: str, open_paren: int) -> str:
    """The last argument of the call whose ``(`` is at ``open_paren``, as written."""
    end = closing(blank(text), open_paren, "(", ")") - 1
    code = blank(text)
    depth, start = 0, open_paren + 1
    for i in range(open_paren + 1, end):
        if code[i] in "([{":
            depth += 1
        elif code[i] in ")]}":
            depth -= 1
        elif code[i] == "," and depth == 0:
            start = i + 1
    return " ".join(text[start:end].split())


def main() -> int:
    problems = []
    seen = set()
    for rel, text in source_files(["src/core/db"], {".cpp"}):
        if rel.rsplit("/", 1)[-1].startswith(SKIP):
            continue
        code = blank(text)
        lines = text.split("\n")
        loops = [(b, e) for b, e, header in bodies(code) if not OVER_TABLES.search(header)]
        for m in CALL.finditer(code):
            if not any(b <= m.start() < e for b, e in loops):
                continue
            key = f"{rel}: {last_argument(text, code.index('(', m.start()))}"
            if key in ALLOWED:
                seen.add(key)
                continue
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} ({key})")
    problems += unused("db_loop_statements.py", sorted(set(ALLOWED) - seen))
    return report("db loop statements", problems)


if __name__ == "__main__":
    sys.exit(main())
