#!/usr/bin/env python3
"""Check that a number read from outside becomes an integer only where it fits.

A cast of a double to an integer type that cannot hold it is undefined
behaviour, and a number read from a stored or synced JSON value, or from
another program's output, can be anything. Such a number becomes an integer
through ``json::int_or``, ``json::int_value``, ``json::style_int`` or
``util::int_from`` (docs/CODING.md, "Numbers read from outside"), which say
when it does not fit. This fails on a ``static_cast`` to an integer type whose
argument reads a double from JSON (``get<double>()``, ``num_or(``) or from a
reader of another program's numbers (``number_or(``, ``number_of(``), in src/,
wherever the cast breaks its line.

    python3 tools/json_int_casts.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

SUFFIXES = {".cpp", ".hpp", ".h", ".mm"}
INTEGER = r"(?:(?:unsigned|signed)\s+)?(?:int|long(?:\s+long)?|short|char)" \
          r"|std::u?int(?:8|16|32|64)_t|std::size_t|size_t|std::ptrdiff_t|q(?:u)?int(?:8|16|32|64)"
CAST = re.compile(r"static_cast<\s*(?:" + INTEGER + r")\s*>\s*\(")
DOUBLE = re.compile(r"get<double>\(\)|\bnum_or\(|\bnumber_or\(|\bnumber_of\(")


def argument(text: str, start: int) -> str:
    """The text inside the parenthesis that opens just before ``start``."""
    depth, i = 1, start
    while i < len(text) and depth:
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
        i += 1
    return text[start:i - 1]


def main() -> int:
    problems = []
    for rel, text in source_files(["src"], SUFFIXES):
        code = blank(text)
        lines = text.split("\n")
        for m in CAST.finditer(code):
            if DOUBLE.search(argument(code, m.end())):
                n = line_of(text, m.start())
                problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (json::int_or or util::int_from)")
    return report("json int casts", problems)


if __name__ == "__main__":
    sys.exit(main())
