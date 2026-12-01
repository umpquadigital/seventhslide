#!/usr/bin/env python3
"""Check that what CMake downloads is the code that was reviewed.

A git tag can be moved to other code, and every configure takes what it
points at then. So each ``FetchContent_Declare`` names either a file and its
SHA-256 (``URL`` with ``URL_HASH SHA256=<64 hex>``, and no git repository,
which CMake would fetch instead), or a commit (``GIT_TAG`` of 40 hex
characters, written there or in the ``set()`` of the variable it names, with
no ``GIT_SHALLOW``, which cannot fetch a commit). This fails on any other,
unless ALLOWED says why it is right there, and on an allowance that matches
nothing.

    python3 tools/fetch_pinned.py    # exit 1 and list each one found
"""
from __future__ import annotations

import re
import sys

from _check import ROOT, line_of, report, unused

DIRS = ["cmake", "src", "tests"]
DECLARE = re.compile(r"\bFetchContent_Declare\s*\(\s*([\w-]+)([^)]*)\)", re.I)
URL = re.compile(r"\bURL\s+\"?https://", re.I)
URL_HASH = re.compile(r"\bURL_HASH\s+\"?SHA256=[0-9a-fA-F]{64}\b")
GIT_REPOSITORY = re.compile(r"\bGIT_REPOSITORY\b")
GIT_SHALLOW = re.compile(r"\bGIT_SHALLOW\b")
GIT_TAG = re.compile(r"\bGIT_TAG\s+\"?([^\s\")]+)")
SET = re.compile(r"\bset\s*\(\s*(\w+)\s+\"?([^\s\")]+)", re.I)
COMMIT = re.compile(r"[0-9a-f]{40}")

# Each file, the dependency it may fetch otherwise, and why.
ALLOWED = {
    "src/server/CMakeLists.txt": {
        # Still fetched by its tag: pin it as the others are, then remove
        # this.
        "ftxui": "the server's settings screens",
    },
}


def cmake_files():
    yield "CMakeLists.txt", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    for d in DIRS:
        for path in sorted((ROOT / d).rglob("*")):
            if path.is_file() and (path.name == "CMakeLists.txt" or path.suffix == ".cmake"):
                yield path.relative_to(ROOT).as_posix(), path.read_text(encoding="utf-8")


def strip_comments(text: str) -> str:
    """``text`` with each ``#`` comment blanked, lines kept."""
    return re.sub(r"#[^\n]*", "", text)


def main() -> int:
    files = [(rel, strip_comments(text)) for rel, text in cmake_files()]
    values = {m.group(1): m.group(2) for _, text in files for m in SET.finditer(text)}
    problems, used = [], set()
    for rel, text in files:
        for m in DECLARE.finditer(text):
            name, body = m.group(1), m.group(2)
            if URL.search(body) and URL_HASH.search(body) and not GIT_REPOSITORY.search(body):
                continue
            tag = GIT_TAG.search(body)
            if tag and not GIT_SHALLOW.search(body):
                ref = tag.group(1)
                var = re.fullmatch(r"\$\{(\w+)\}", ref)
                if COMMIT.fullmatch(values.get(var.group(1), "") if var else ref):
                    continue
            if name.lower() in ALLOWED.get(rel, {}):
                used.add((rel, name.lower()))
                continue
            problems.append(f"{rel}:{line_of(text, m.start())}: {name} is fetched by neither "
                            "a file with its SHA256 nor a 40-character commit")
    problems += unused("fetch_pinned.py", [f"{rel}: {name}" for rel, names in ALLOWED.items()
                                           for name in names if (rel, name) not in used])
    return report("fetch_pinned", problems)


if __name__ == "__main__":
    sys.exit(main())
