#!/usr/bin/env python3
"""Check that every file under fixtures/ is one a test reads.

A fixture nothing reads is dead weight that looks like evidence: a golden
nobody compares, kept up to date by hand or not at all. A file counts as read
when the C++ of tests/ names it in one of these ways:

- its path under fixtures/ (``songs/import/plain.txt``);
- its file name, in a file that also names its directory (``plain.txt``
  with ``import``);
- its stem, its directory and the rest of its name, each as a string, for
  the tests that build ``stem + ".xml"`` and ``stem + ".expected.json"``
  (``require_matches_golden("openlyrics_basic")`` with ``"songs"`` and
  ``".expected.json"``);
- an id in the manifest a test iterates, by the names in BY_ID.

A directory's README.md and the fixture fonts' licence are read by people,
not tests, so they are not checked.
"""
import json
import pathlib
import re
import sys

from _check import CPP, ROOT, report, source_files

FIXTURES = ROOT / "fixtures"
DOCS = {"README.md", "OFL.txt"}

# Fixtures that tests/test_render_smoke.cpp names by an id in
# oracle/manifest.json, and how it builds the name.
BY_ID = {
    "oracle/{}.json": '(id + ".json")',
    "render_smoke/{}_line0.png": '(id + "_line0.png")',
}


def by_id(test: str) -> set[str]:
    """The fixtures of BY_ID whose names ``test`` still builds."""
    ids = json.loads((FIXTURES / "oracle/manifest.json").read_text(encoding="utf-8"))["fixtures"]
    return {name.format(i) for name, built in BY_ID.items() if built in test for i in ids}


def named(rel: str, texts: dict[str, str]) -> bool:
    path = pathlib.PurePosixPath(rel)
    name = re.compile(r"(?<![\w.-])" + re.escape(path.name) + r"(?![\w.])")
    folder = re.compile(r"\b" + re.escape(path.parent.name) + r"\b")
    stem, dot, rest = path.name.partition(".")
    built = ('"' + stem + '"', '"' + path.parent.name + '"', '"' + dot + rest + '"')
    for text in texts.values():
        if rel in text:
            return True
        # The file name, where the folder is named too: not schema/library.txt
        # vouching for a bibles/library.txt.
        if name.search(text) and folder.search(text):
            return True
        # Stem, folder and the rest of the name, each a string: not the stem of
        # a live zefania_sample.xml vouching for a zefania_sample.old.xml.
        if dot and all(part in text for part in built):
            return True
    return False


def main() -> int:
    texts = dict(source_files(["tests"], CPP))
    problems = []
    vouched = by_id(texts.get("tests/test_render_smoke.cpp", ""))
    for path in sorted(p for p in FIXTURES.rglob("*") if p.is_file()):
        rel = path.relative_to(FIXTURES).as_posix()
        if path.name in DOCS or rel in vouched or named(rel, texts):
            continue
        problems.append(f"fixtures/{rel}: nothing reads it")
    return report("fixture refs", problems)


if __name__ == "__main__":
    sys.exit(main())
