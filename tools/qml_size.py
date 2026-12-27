#!/usr/bin/env python3
"""Check that no QML file grows past LIMIT lines.

A QML file holds one job a reader can keep in mind. One that does more is
split by job, into a view-model, a pane, a section or a layer of its own. This
fails on a QML file under src/ longer than LIMIT lines.

The files longer than that are ALLOWED up to the length given. One no longer
than LIMIT, or gone, leaves the list.
"""
import sys
from collections.abc import Iterable

from _check import report, source_files, unused

LIMIT = 800

# path -> lines: the files longer than LIMIT.
ALLOWED = {}


def problems_in(files: Iterable[tuple[str, str]], allowed: dict[str, int],
                limit: int = LIMIT) -> list[str]:
    """What is wrong with ``files`` (each path and text) against ``allowed``
    (path -> lines) and ``limit``."""
    problems = []
    seen = set()
    for rel, text in files:
        n = len(text.splitlines())
        if rel not in allowed:
            if n > limit:
                problems.append(f"{rel}: {n} lines, over {limit}: split it by job")
            continue
        seen.add(rel)
        if n <= limit:
            problems.append(f"tools/qml_size.py: {rel} is {n} lines, within {limit}: "
                            "remove it from ALLOWED")
        elif n > allowed[rel]:
            problems.append(f"{rel}: {n} lines, past the {allowed[rel]} ALLOWED gives it: "
                            "split it by job")
    return problems + unused("qml_size.py", sorted(set(allowed) - seen))


def main() -> int:
    return report("QML file sizes", problems_in(source_files(["src"], {".qml"}), ALLOWED))


if __name__ == "__main__":
    sys.exit(main())
