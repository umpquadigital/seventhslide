#!/usr/bin/env python3
"""Check a release tag against the version in CMakeLists.txt, and say what to build.

A release is tagged ``v`` and the project version (``v1.3.0``); a pre-release
adds a label after a dash (``v1.3.0-beta.2``), which becomes
SEVENTHSLIDE_VERSION_LABEL. A tag whose numbers are not the project's is
refused, so the version is changed in CMakeLists.txt first, not only in the
tag. A tag is refused too while the release key's public half is not in
src/core/include/seventhslide/update/release_key.hpp as a minisign public key:
a build without it checks for no updates. Without a tag (a release workflow
started by hand on a branch), the project version is built with the label
``alpha.dev.N``, N the workflow's run number: a trial calls itself 1.3.0-alpha.dev.N,
which comes before every beta and release of 1.3.0 for the app, apt and rpm alike
(``dev.N`` alone would come after ``beta``), so a beta or release installs over it
as an upgrade and the app offers it one.

Prints ``name=value`` lines, as $GITHUB_OUTPUT takes them:

    version=1.3.0-beta.2   what the app calls itself
    label=beta.2           SEVENTHSLIDE_VERSION_LABEL (empty for a release)
    prerelease=true        whether GitHub marks the release a pre-release

    python3 tools/release_version.py --tag v1.3.0-beta.2   # exit 1 if it does not match
    python3 tools/release_version.py --run 57              # a trial: 1.3.0-alpha.dev.57
"""
from __future__ import annotations

import argparse
import base64
import binascii
import re
import sys

from _check import ROOT

# The project() call's VERSION, the version's only home.
PROJECT_VERSION = re.compile(r"^project\(SeventhSlide\s.*?^\s*VERSION\s+(\d+\.\d+\.\d+)\s*$",
                             re.MULTILINE | re.DOTALL)
# The release key's public half, the app's only home for it.
RELEASE_KEY_FILE = ROOT / "src" / "core" / "include" / "seventhslide" / "update" / "release_key.hpp"
RELEASE_KEY = re.compile(r'k_release_key\s*=\s*"([^"]*)"')
# v1.3.0 or v1.3.0-beta.2: the label letters, digits and dots, as CMakeLists.txt
# takes it.
TAG = re.compile(r"^v(\d+\.\d+\.\d+)(?:-([0-9A-Za-z]+(?:\.[0-9A-Za-z]+)*))?$")


def project_version(cmake_text: str) -> str:
    match = PROJECT_VERSION.search(cmake_text)
    if not match:
        raise ValueError("CMakeLists.txt has no project(SeventhSlide VERSION x.y.z)")
    return match.group(1)


def check_release_key(header_text: str) -> None:
    """Refuse a release_key.hpp whose key is not a minisign public key's line."""
    match = RELEASE_KEY.search(header_text)
    if not match or not match.group(1):
        raise ValueError(f"{RELEASE_KEY_FILE.relative_to(ROOT)} has no release key: a release "
                         "built now would check for no updates (docs/BUILDING.md, "
                         "\"Signing a release\")")
    try:
        key = base64.b64decode(match.group(1), validate=True)
    except binascii.Error:
        key = b""
    # "Ed", the key's 8-byte id, the 32-byte Ed25519 key.
    if len(key) != 42 or not key.startswith(b"Ed"):
        raise ValueError(f"the release key in {RELEASE_KEY_FILE.relative_to(ROOT)} is not a "
                         "minisign public key's line (tools/sign_release.py public-key prints it)")


def release(tag: str | None, version: str, run: int | None) -> dict[str, str]:
    """What to build for ``tag`` when the project is ``version``; without a tag
    (None), the trial of the workflow's run ``run``."""
    if tag is None:
        # "alpha" sorts before "beta" as SemVer, dpkg and rpm compare labels,
        # and the run number orders trials among themselves.
        label = f"alpha.dev.{run}"
    else:
        match = TAG.match(tag)
        if not match:
            raise ValueError(f"tag {tag!r} is not v1.2.3 or v1.2.3-label (letters, digits, dots)")
        numbers, label = match.group(1), match.group(2) or ""
        if numbers != version:
            raise ValueError(f"tag {tag} is version {numbers}, but CMakeLists.txt says {version}: "
                             "change the project VERSION there first")
    return {
        "version": f"{version}-{label}" if label else version,
        "label": label,
        "prerelease": "true" if label else "false",
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    build = parser.add_mutually_exclusive_group(required=True)
    build.add_argument("--tag", help="the release tag (v1.3.0, v1.3.0-beta.2)")
    build.add_argument("--run", type=int, help="a trial: the workflow's run number, which labels it")
    args = parser.parse_args()
    try:
        version = project_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
        out = release(args.tag, version, args.run)
        if args.tag is not None:
            check_release_key(RELEASE_KEY_FILE.read_text(encoding="utf-8"))
    except ValueError as error:
        print(f"release_version: {error}", file=sys.stderr)
        return 1
    for name, value in out.items():
        print(f"{name}={value}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
