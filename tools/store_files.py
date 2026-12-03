#!/usr/bin/env python3
"""Check that this computer's own files are written through StoreFile.

The files the app keeps for this computer in its data folder (the library
list, the destinations, its sync key, its settings) are written by
``library::StoreFile`` (``src/core/library/store_file.cpp``), which never
writes over a file it found damaged or could not read, and makes each file
whole and the computer user's alone (docs/CODING.md, "This computer's own
files"). This fails on any other file in src/core/library that writes a file
itself: ``write_file_atomically``, ``write_new_file_atomically``,
``write_cache_file``, ``move_file_durably``, ``std::ofstream``, ``fopen`` or
``QFile``.

    python3 tools/store_files.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files

SUFFIXES = {".cpp", ".hpp", ".h"}
HELPER = "src/core/library/store_file.cpp"
WRITES = re.compile(
    r"\b(?:write_file_atomically|write_new_file_atomically|write_cache_file|move_file_durably"
    r"|ofstream|fopen|QFile)\b"
)


def main() -> int:
    problems = []
    for rel, text in source_files(["src/core/library"], SUFFIXES):
        if rel == HELPER:
            continue
        code = blank(text)
        for m in WRITES.finditer(code):
            n = line_of(code, m.start())
            line = text.split("\n")[n - 1].strip()
            problems.append(f"{rel}:{n}: {line} (write through library::StoreFile)")
    return report("store files", problems)


if __name__ == "__main__":
    sys.exit(main())
