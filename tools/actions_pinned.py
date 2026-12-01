#!/usr/bin/env python3
"""Check that the GitHub workflows run only the code that was reviewed.

A tag or a branch on another repository can be moved to other code, so a
step names an action from outside this repository by the 40-character commit
it runs, with the version that commit is in a comment after it:

    - uses: actions/checkout@<commit> # v4.4.0

A step may also name an action of this repository (``./.github/actions/x``)
or a container image by its digest (``docker://image@sha256:<digest>``).
And each workflow says at its top that its jobs' token may only read
(``permissions:`` with each scope ``read`` or ``none``), so no job gets the
repository's default by leaving it out; a job that needs more grants it on
itself. This fails on any ``uses:`` in .github/workflows or a
.github/actions/*/action.yml that is none of those, and on a workflow whose
top-level ``permissions:`` is missing or grants a write. (A job's
``container:`` is not checked: the release builds in each distribution's own
image of the release it packages for.)

    python3 tools/actions_pinned.py    # exit 1 and list each one found
"""
from __future__ import annotations

import re
import sys

from _check import ROOT, report

# A step's ``uses:``, as a key of its own (``- uses:`` or ``uses:``), not a
# word in a comment.
USES = re.compile(r"^\s*(?:-\s+)?uses:\s*(\S+)(.*)$")
PINNED = re.compile(r"[\w.-]+/[\w.-]+(?:/[\w./-]+)?@[0-9a-f]{40}")
VERSION_COMMENT = re.compile(r"\s+#\s*v\d+(?:\.\d+)*\b")
IMAGE = re.compile(r"docker://\S+@sha256:[0-9a-f]{64}")
# The top-level ``permissions:``: a value on its line, or the indented
# ``scope: access`` lines under it.
PERMISSIONS = re.compile(r"^permissions:[ \t]*(\S[^\n#]*)?((?:\n[ \t]+\S[^\n]*)*)", re.M)
SCOPE = re.compile(r"^\s+([\w-]+):\s*([\w-]+)", re.M)


def permission_problems(rel: str, text: str) -> list[str]:
    m = PERMISSIONS.search(text)
    if not m:
        return [f"{rel}: no top-level permissions: block"]
    value = (m.group(1) or "").strip()
    if value:
        ok = value in ("{}", "read-all")
        return [] if ok else [f"{rel}: top-level permissions: {value} is more than read"]
    return [f"{rel}: top-level permissions: {scope}: {access} is more than read"
            for scope, access in SCOPE.findall(m.group(2)) if access not in ("read", "none")]


def problems_in(rel: str, text: str) -> list[str]:
    problems = []
    for n, line in enumerate(text.split("\n"), 1):
        m = USES.match(line)
        if not m:
            continue
        ref, rest = m.group(1).strip("'\""), m.group(2)
        if ref.startswith("./") or IMAGE.fullmatch(ref):
            continue
        if not PINNED.fullmatch(ref):
            problems.append(f"{rel}:{n}: {ref} is not pinned to a 40-character commit")
        elif not VERSION_COMMENT.match(rest):
            problems.append(f"{rel}:{n}: {ref} has no '# vX.Y.Z' comment naming its version")
    return problems


def main() -> int:
    problems = []
    workflows = sorted(p for p in (ROOT / ".github" / "workflows").glob("*")
                       if p.suffix in (".yml", ".yaml"))
    actions = sorted((ROOT / ".github" / "actions").glob("*/action.y*ml"))
    for path in workflows + actions:
        rel = path.relative_to(ROOT).as_posix()
        text = path.read_text(encoding="utf-8")
        problems += problems_in(rel, text)
        if path in workflows:
            problems += permission_problems(rel, text)
    return report("actions_pinned", problems)


if __name__ == "__main__":
    sys.exit(main())
