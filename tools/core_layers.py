#!/usr/bin/env python3
"""Check that src/core's modules include only the modules beneath them.

Core is one static library, so a cycle between its modules still builds; this
is the check that keeps the layering in docs/CODING.md true. A module may
include its own headers and those of any module in a lower tier. Modules in
the same tier are independent of each other.

    python3 tools/core_layers.py        # exit 1 and list each wrong include

Core must not include src/devsupport either (that library is for tests and
tools only).
"""

# The `str | None` annotations on macOS's own Python 3.9 too.
from __future__ import annotations

import re
import sys

from _check import blank, report, source_files

# Lowest first. Keep in step with docs/CODING.md.
TIERS = [
    ["util"],
    ["json", "geom", "platform", "media", "crypto", "music"],
    ["fonts", "library", "update"],
    ["model"],
    ["parse"],
    ["canvas"],
    ["layout"],
    ["freeform"],
    ["theme", "db"],
    ["build", "sync", "exchange"],
    ["scene"],
    ["session"],
    ["signage"],
]

CORE = "src/core/"
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]seventhslide/(\w+)/')


def module_of(rel: str) -> str | None:
    """The module a file of src/core (its path from there) belongs to."""
    parts = rel.split("/")
    if parts[0] == "include":
        parts = parts[2:]  # include/seventhslide/<module>/...
    return parts[0] if len(parts) > 1 else None


def main() -> int:
    tier = {m: i for i, names in enumerate(TIERS) for m in names}
    problems: list[str] = []
    for path, text in source_files([CORE], {".hpp", ".cpp"}):
        rel = path[len(CORE):]
        mod = module_of(rel)
        if mod is None:
            continue
        if mod not in tier:
            problems.append(f"{rel}: module '{mod}' has no tier")
            continue
        # An include's path is a string: comments go, strings stay.
        for n, line in enumerate(blank(text, strings=False).split("\n"), 1):
            m = INCLUDE.match(line)
            if not m or m.group(1) == mod:
                continue
            dep = m.group(1)
            where = f"{rel}:{n}"
            if dep == "devsupport":
                problems.append(f"{where}: core includes devsupport")
            elif dep not in tier:
                problems.append(f"{where}: '{dep}' has no tier")
            elif tier[dep] >= tier[mod]:
                problems.append(f"{where}: {mod} includes {dep}/")
    return report("core layers", problems)


if __name__ == "__main__":
    sys.exit(main())
