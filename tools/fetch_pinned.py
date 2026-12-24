#!/usr/bin/env python3
"""Check that what CMake downloads is the code that was reviewed.

A git tag can be moved to other code, and every configure takes what it
points at then. So each ``FetchContent_Declare`` names a file and its SHA-256
(``URL https://...`` with ``URL_HASH SHA256=<64 hex>``), and no git
repository, which CMake would fetch instead: a commit is fetched as its
archive. This fails on any other.

    python3 tools/fetch_pinned.py    # exit 1 and list each one found
"""
from __future__ import annotations

import re
import sys

from _check import ROOT, line_of, report, source_files

DIRS = ["cmake", "src", "tests"]
DECLARE = re.compile(r"\bFetchContent_Declare\s*\(\s*([\w-]+)([^)]*)\)", re.I)
URL = re.compile(r"\bURL\s+\"?https://", re.I)
URL_HASH = re.compile(r"\bURL_HASH\s+\"?SHA256=[0-9a-fA-F]{64}\b")
GIT_REPOSITORY = re.compile(r"\bGIT_REPOSITORY\b")


def strip_comments(text: str) -> str:
    """``text`` with each ``#`` comment blanked, lines kept."""
    return re.sub(r"#[^\n]*", "", text)


def main() -> int:
    files = [("CMakeLists.txt", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")),
             *source_files(DIRS, {".cmake", ".txt"})]
    problems = []
    for rel, text in files:
        text = strip_comments(text)
        for m in DECLARE.finditer(text):
            name, body = m.group(1), m.group(2)
            if not (URL.search(body) and URL_HASH.search(body)) or GIT_REPOSITORY.search(body):
                problems.append(f"{rel}:{line_of(text, m.start())}: {name} is not fetched as a file "
                                "with its SHA256")
    return report("fetch_pinned", problems)


if __name__ == "__main__":
    sys.exit(main())
