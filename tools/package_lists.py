#!/usr/bin/env python3
"""Check that each platform's list of packages is the same wherever it is
written.

docs/BUILDING.md lists the packages a person installs to build on each system,
and CI and the release install the same ones; the 26.04 deb's Depends names
each QML module its job installs. The Fedora and Ubuntu 26.04 jobs of
release.yml install theirs in a container before the checkout, so they cannot
share a file of this repository; each copy is held to the others here instead.
This fails when a list names a package another copy of it lacks, apart from
what LISTS lets a copy add: what a job needs beyond building (git for its
checkout, the packaging tools).
"""
from __future__ import annotations

import re
import sys

from _check import ROOT, report

BUILDING = "docs/BUILDING.md"
RELEASE = ".github/workflows/release.yml"
PACKAGING = "cmake/SeventhSlidePackaging.cmake"
DEB_JOB = "deb-ubuntu-26-04"
QML_MODULE = re.compile(r"\bqml6-module-[\w-]+")
INSTALL = re.compile(r"\b(?:dnf|apt-get|brew) install\b")

# Each platform: where its copies are, as (file, docs heading or job id,
# packages that copy may add and why).
LISTS = {
    "Fedora": [
        (BUILDING, "### Fedora", {}),
        (RELEASE, "rpm", {"git": "the checkout", "rpm-build": "CPack's rpm"}),
    ],
    "Ubuntu 24.04": [
        (BUILDING, "### Ubuntu 24.04 / Mint 22", {}),
        (".github/actions/linux-deps/action.yml", None, {}),
    ],
    "Ubuntu 26.04": [
        (BUILDING, "### Ubuntu 26.04", {}),
        (RELEASE, DEB_JOB, {
            "ca-certificates": "the checkout", "git": "the checkout",
            "file": "dpkg-shlibdeps", "dpkg-dev": "dpkg-shlibdeps"}),
    ],
    "macOS": [
        (BUILDING, "## macOS", {}),
        (".github/workflows/macos.yml", "build-and-test", {}),
        (RELEASE, "dmg", {}),
    ],
    "MSYS2": [
        (".github/workflows/windows.yml", "build-and-test", {}),
        (RELEASE, "exe", {}),
    ],
}


def section(text: str, heading: str) -> str:
    """The part of a Markdown ``text`` under ``heading``, to the next heading
    of its level or above."""
    level = heading.split()[0]
    start = text.index("\n" + heading + "\n")
    end = re.compile(r"\n#{1,%d} " % len(level)).search(text, start + 1)
    return text[start:end.start() if end else len(text)]


def job(text: str, name: str) -> str:
    """The lines of job ``name`` in a workflow's ``text``."""
    start = text.index(f"\n  {name}:\n")
    end = re.compile(r"\n  \S").search(text, start + 1)
    return text[start:end.start() if end else len(text)]


def packages(text: str) -> list[str]:
    """The packages of the first install command in ``text`` (its lines
    joined where they end in a backslash), else of its ``pacboy:`` list."""
    m = INSTALL.search(text)
    if m:
        command = re.split(r"(?<!\\)\n", text[m.end():], maxsplit=1)[0]
        command = re.split(r"&&|;|\|", command)[0]
        return [w for w in command.replace("\\\n", " ").split() if not w.startswith("-")]
    m = re.search(r"\n(\s*)pacboy:\s*>-?\n((?:\1\s+\S.*\n)+)", text)
    if m:
        return m.group(2).split()
    return []


def main() -> int:
    problems = []
    for platform, copies in LISTS.items():
        found = []
        for rel, where, extra in copies:
            text = (ROOT / rel).read_text(encoding="utf-8")
            label = rel if where is None else f"{rel} ({where})"
            try:
                part = text if where is None else (
                    section(text, where) if rel.endswith(".md") else job(text, where))
            except ValueError:
                problems.append(f"{label}: not found; update LISTS in tools/package_lists.py")
                continue
            names = packages(part)
            if not names:
                problems.append(f"{label}: no {platform} package list found")
                continue
            problems += [f"tools/package_lists.py: LISTS lets {label} add {e}, which it does not install; remove it"
                         for e in sorted(set(extra) - set(names))]
            found.append((label, set(names) - set(extra)))
            if where == DEB_JOB:
                # The app loads QML modules as it runs, so nothing else says
                # when the deb does not depend on one it was built with.
                built = set(filter(QML_MODULE.fullmatch, names))
                depends = set(QML_MODULE.findall((ROOT / PACKAGING).read_text(encoding="utf-8")))
                problems += [f"{PACKAGING}: the deb's Depends lacks {name}, which {label} installs"
                             for name in sorted(built - depends)]
                problems += [f"{label}: {name}, in the deb's Depends in {PACKAGING}, is missing"
                             for name in sorted(depends - built)]
        for label, names in found[1:]:
            first, base = found[0]
            for name in sorted(names - base):
                problems.append(f"{label}: {platform} package {name} is not in {first}")
            for name in sorted(base - names):
                problems.append(f"{label}: {platform} package {name} from {first} is missing")
    return report("package_lists", problems)


if __name__ == "__main__":
    sys.exit(main())
