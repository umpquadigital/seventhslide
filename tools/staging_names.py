#!/usr/bin/env python3
"""Check that every staging name is made and recognised in one place.

A file an import, a conversion or a download is still writing goes under a
staging name (``library::staging_path``), and the sweep after a crash removes
what ``library::is_staging_name`` recognises. A name spelled out anywhere else
could differ from what the sweep looks for and be left behind. This fails on
``k_staging_prefix`` or ``k_staging_suffix`` in src/ outside
seventhslide/library/library.hpp and src/core/library/library.cpp.

    python3 tools/staging_names.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

SUFFIXES = {".cpp", ".hpp", ".h", ".mm"}
SKIPPED = {"src/core/include/seventhslide/library/library.hpp", "src/core/library/library.cpp"}
NAME = re.compile(r"\bk_staging_(?:prefix|suffix)\b")


def main() -> int:
    problems = []
    for rel, text in source_files(["src"], SUFFIXES, skip=SKIPPED):
        lines = text.split("\n")
        for m in NAME.finditer(blank(text)):
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (library::staging_path or is_staging_name)")
    return report("staging names", problems)


if __name__ == "__main__":
    sys.exit(main())
