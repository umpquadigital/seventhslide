#!/usr/bin/env python3
"""Check that src/core's modules include only the modules beneath them.

Core is one static library, so a cycle between its modules still builds; this
is the check that keeps the layering in docs/CODING.md true. A module may
include its own headers and those of any module in a lower tier. Modules in
the same tier are independent of each other.
"""

import re
import sys

from _check import ROOT, blank, report, source_files

# Lowest first: the doc's numbered list. A line with more on it than names in
# backticks is not read.
TIERS = [re.findall(r"`(\w+)`", line)
         for line in (ROOT / "docs/CODING.md").read_text(encoding="utf-8").split("\n")
         if re.fullmatch(r"\d+\. `\w+`(?:, `\w+`)*", line)]

INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]seventhslide/(\w+)/')


def main() -> int:
    tier = {m: i for i, names in enumerate(TIERS) for m in names}
    problems: list[str] = []
    for rel, text in source_files(["src/core"], {".hpp", ".cpp"}):
        mod = rel.removeprefix("src/core/").removeprefix("include/seventhslide/").split("/")[0]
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
            if dep not in tier:
                problems.append(f"{where}: '{dep}' has no tier")
            elif tier[dep] >= tier[mod]:
                problems.append(f"{where}: {mod} includes {dep}/")
    return report("core layers", problems)


if __name__ == "__main__":
    sys.exit(main())
