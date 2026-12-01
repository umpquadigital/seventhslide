#!/usr/bin/env python3
"""Sign a release's checksums with the release key, before the release is published.

The release workflow puts every package and their checksums (SHA2-256SUMS) in a
draft release. The owner signs the checksums with this, on their own computer,
where the release key's secret half is kept: never in the repository or its
workflows, where anyone who could change a workflow could use it. It adds two
files to the draft:

    SHA2-256SUMS.sig   minisign's signature (Ed25519 over the file's BLAKE2b-512),
                       which the app checks with the key built into it, and
                       anyone can check with the minisign tool
    SHA2-256SUMS.asc   a GPG signature, for those who check with GPG

The minisign signature's trusted comment is "SeventhSlide <version>": the app
takes a release's checksums only with its own version's
(src/core/include/seventhslide/update/signed_release.hpp).

The release key is an Ed25519 key in a PEM file, under a passphrase:

    openssl genpkey -algorithm ed25519 -aes-256-cbc -out seventhslide-release.pem

Signing needs OpenSSL 3 (openssl pkeyutl -rawin), and gpg for the .asc; a
release needs gh, signed in to GitHub. Only the Python standard library.

    python3 tools/sign_release.py public-key KEY.pem
    python3 tools/sign_release.py sign-file KEY.pem 1.3.0 SHA2-256SUMS [--gpg-key ID]
    python3 tools/sign_release.py release KEY.pem v1.3.0 --gpg-key ID [--repo OWNER/NAME]

``public-key`` prints the key as a minisign public key file holds it, its id
and fingerprint, and the line for update/release_key.hpp. ``sign-file`` writes
FILE.sig (and FILE.asc) beside FILE, and checks them. ``release`` checks that
the tag's release is a draft, not signed yet, whose every file is in its
SHA2-256SUMS and no other; then signs the checksums and uploads both
signatures. Publish the draft on GitHub after that.

The passphrase is asked for once; ``--passphrase-fd N`` reads it from a file
descriptor instead (for scripts and tests).
"""

# The `str | None` annotations on macOS's own Python 3.9 too.
from __future__ import annotations

import argparse
import base64
import getpass
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

SUMS = "SHA2-256SUMS"
VERSION = r"\d+\.\d+\.\d+(?:-[0-9A-Za-z]+(?:\.[0-9A-Za-z]+)*)?"
TAG = re.compile(rf"^v({VERSION})$")
VERSION_ONLY = re.compile(rf"^{VERSION}$")
# An Ed25519 public key in DER (SubjectPublicKeyInfo): these 12 bytes, then the key.
SPKI_PREFIX = bytes.fromhex("302a300506032b6570032100")


class Failure(Exception):
    """A step that did not work: what to tell the owner."""


def trusted_comment(version: str) -> str:
    """What the app expects the signature of ``version``'s checksums to say."""
    return f"SeventhSlide {version}"


def run(command: list[str], data: bytes | None = None, pass_fds: tuple[int, ...] = (),
        env: dict[str, str] | None = None) -> bytes:
    try:
        result = subprocess.run(command, input=data, capture_output=True, pass_fds=pass_fds,
                                env=env, check=False)
    except FileNotFoundError as error:
        raise Failure(f"{command[0]} is not installed") from error
    if result.returncode != 0:
        why = result.stderr.decode(errors="replace").strip() or f"exit {result.returncode}"
        raise Failure(f"{' '.join(command[:2])} failed: {why}")
    return result.stdout


class ReleaseKey:
    """The release key's secret half, in its PEM file, used through openssl."""

    def __init__(self, pem: pathlib.Path, passphrase_fd: int | None = None):
        self.pem = pem
        try:
            text = pem.read_text(encoding="ascii")
        except OSError as error:
            raise Failure(f"{pem} cannot be read: {error.strerror}") from error
        self.passphrase: str | None = None
        if "ENCRYPTED" in text:
            if passphrase_fd is not None:
                with os.fdopen(passphrase_fd, encoding="utf-8", closefd=False) as source:
                    self.passphrase = source.readline().rstrip("\n")
            else:
                self.passphrase = getpass.getpass(f"Passphrase for {pem}: ")
        der = self._openssl(["pkey", "-in", str(pem), "-pubout", "-outform", "DER"])
        if len(der) != len(SPKI_PREFIX) + 32 or not der.startswith(SPKI_PREFIX):
            raise Failure(f"{pem} is not an Ed25519 key")
        self.public = der[len(SPKI_PREFIX):]
        # The key's 8-byte name in minisign's files: from the key itself, so
        # there is nothing to keep beside it.
        self.key_id = hashlib.sha256(self.public).digest()[:8]

    def _openssl(self, args: list[str]) -> bytes:
        command = ["openssl", *args]
        if self.passphrase is None:
            return run(command)
        read_end, write_end = os.pipe()
        try:
            os.write(write_end, (self.passphrase + "\n").encode())
            os.close(write_end)
            return run([*command, "-passin", f"fd:{read_end}"], pass_fds=(read_end,))
        finally:
            os.close(read_end)

    def sign(self, message: bytes) -> bytes:
        """The key's Ed25519 signature of ``message``."""
        with tempfile.TemporaryDirectory() as work:
            path = pathlib.Path(work) / "message"
            path.write_bytes(message)
            signature = self._openssl(["pkeyutl", "-sign", "-rawin", "-inkey", str(self.pem),
                                       "-in", str(path)])
        if len(signature) != 64:
            raise Failure("openssl made no Ed25519 signature")
        return signature

    def shown_id(self) -> str:
        """The id as minisign shows it: its bytes the other way round, in hex."""
        return self.key_id[::-1].hex().upper()

    def minisign_public_key(self) -> str:
        """The line of a minisign public key file the app and minisign read."""
        return base64.b64encode(b"Ed" + self.key_id + self.public).decode()


def verify_ed25519(public: bytes, message: bytes, signature: bytes) -> bool:
    """Whether ``signature`` is ``public``'s of ``message``, as openssl checks it."""
    pem = ("-----BEGIN PUBLIC KEY-----\n" + base64.b64encode(SPKI_PREFIX + public).decode()
           + "\n-----END PUBLIC KEY-----\n")
    with tempfile.TemporaryDirectory() as work:
        folder = pathlib.Path(work)
        (folder / "key.pem").write_text(pem, encoding="ascii")
        (folder / "message").write_bytes(message)
        (folder / "signature").write_bytes(signature)
        result = subprocess.run(
            ["openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-inkey", str(folder / "key.pem"),
             "-in", str(folder / "message"), "-sigfile", str(folder / "signature")],
            capture_output=True, check=False)
    return result.returncode == 0


def minisign_signature(key: ReleaseKey, data: bytes, comment: str) -> str:
    """A minisign signature file for ``data``: prehashed ("ED"), as minisign makes one."""
    signature = key.sign(hashlib.blake2b(data, digest_size=64).digest())
    signed_comment = key.sign(signature + comment.encode())
    return (f"untrusted comment: signature from SeventhSlide's release key {key.shown_id()}\n"
            + base64.b64encode(b"ED" + key.key_id + signature).decode() + "\n"
            + f"trusted comment: {comment}\n"
            + base64.b64encode(signed_comment).decode() + "\n")


def check_minisign_signature(key: ReleaseKey, data: bytes, text: str, comment: str) -> None:
    lines = text.split("\n")
    fields = base64.b64decode(lines[1])
    signature = fields[10:]
    if (fields[:2] != b"ED" or fields[2:10] != key.key_id or lines[2] != f"trusted comment: {comment}"
            or not verify_ed25519(key.public, hashlib.blake2b(data, digest_size=64).digest(),
                                  signature)
            or not verify_ed25519(key.public, signature + comment.encode(),
                                  base64.b64decode(lines[3]))):
        raise Failure("the minisign signature just made does not check out")


def sign_file(key: ReleaseKey, version: str, path: pathlib.Path, gpg_key: str | None) -> list[pathlib.Path]:
    """Write ``path``.sig (and ``path``.asc with ``gpg_key``) and check them."""
    if not VERSION_ONLY.match(version):
        raise Failure(f"{version!r} is not a version: 1.3.0 or 1.3.0-beta.2")
    data = path.read_bytes()
    comment = trusted_comment(version)
    text = minisign_signature(key, data, comment)
    check_minisign_signature(key, data, text, comment)
    made = [path.with_name(path.name + ".sig")]
    made[0].write_text(text, encoding="utf-8")
    if gpg_key:
        asc = path.with_name(path.name + ".asc")
        # Not --batch: gpg asks for the key's passphrase as it does for any.
        run(["gpg", "--yes", "--armor", "--detach-sign", "--local-user", gpg_key,
             "--output", str(asc), str(path)])
        run(["gpg", "--batch", "--verify", str(asc), str(path)])
        made.append(asc)
    return made


def listed_names(sums: str) -> set[str]:
    """The file names a SHA2-256SUMS lists, as sha256sum writes them."""
    names = set()
    for line in sums.splitlines():
        parts = line.split()
        if len(parts) == 2 and len(parts[0]) == 64:
            names.add(parts[1].removeprefix("*"))
    return names


def release(key: ReleaseKey, tag: str, gpg_key: str, repo: str | None) -> None:
    match = TAG.match(tag)
    if not match:
        raise Failure(f"tag {tag!r} is not v1.2.3 or v1.2.3-label")
    where = ["--repo", repo] if repo else []
    shown = json.loads(run(["gh", "release", "view", tag, "--json", "isDraft,assets", *where]))
    if not shown.get("isDraft"):
        raise Failure(f"release {tag} is published already: a release is signed while a draft")
    names = {asset["name"] for asset in shown.get("assets", [])}
    signatures = {f"{SUMS}.sig", f"{SUMS}.asc"} & names
    if signatures:
        raise Failure(f"release {tag} already has {', '.join(sorted(signatures))}")
    if SUMS not in names:
        raise Failure(f"release {tag} has no {SUMS}")
    with tempfile.TemporaryDirectory() as work:
        folder = pathlib.Path(work)
        run(["gh", "release", "download", tag, "--pattern", SUMS, "--dir", work, *where])
        sums = folder / SUMS
        listed = listed_names(sums.read_text(encoding="utf-8"))
        unlisted = names - {SUMS} - listed
        missing = listed - names
        if unlisted or missing:
            raise Failure(f"{SUMS} does not list the release's files: not listed "
                          f"{sorted(unlisted)}, listed but not there {sorted(missing)}")
        made = sign_file(key, match.group(1), sums, gpg_key)
        run(["gh", "release", "upload", tag, *[str(path) for path in made], *where])
    print(f"{tag}: {SUMS} signed and its signatures uploaded. Publish the draft on GitHub.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--passphrase-fd", type=int,
                        help="read the key's passphrase from this file descriptor")
    commands = parser.add_subparsers(dest="command", required=True)
    shown = commands.add_parser("public-key", help="print the key's public half")
    shown.add_argument("key", type=pathlib.Path)
    one = commands.add_parser("sign-file", help="sign one file of a version")
    one.add_argument("key", type=pathlib.Path)
    one.add_argument("version")
    one.add_argument("file", type=pathlib.Path)
    one.add_argument("--gpg-key", help="also sign with this GPG key (FILE.asc)")
    draft = commands.add_parser("release", help="sign a draft release's checksums and upload")
    draft.add_argument("key", type=pathlib.Path)
    draft.add_argument("tag")
    draft.add_argument("--gpg-key", required=True, help="the GPG key for SHA2-256SUMS.asc")
    draft.add_argument("--repo", help="OWNER/NAME, when not this checkout's own")
    args = parser.parse_args()
    try:
        key = ReleaseKey(args.key, args.passphrase_fd)
        if args.command == "public-key":
            print(f"untrusted comment: minisign public key {key.shown_id()}")
            print(key.minisign_public_key())
            print()
            print(f"Key id:      {key.shown_id()}")
            print(f"Fingerprint: {hashlib.sha256(key.public).hexdigest()}")
            print("For src/core/include/seventhslide/update/release_key.hpp:")
            print(f'inline constexpr std::string_view k_release_key = "{key.minisign_public_key()}";')
        elif args.command == "sign-file":
            for path in sign_file(key, args.version, args.file, args.gpg_key):
                print(path)
        else:
            release(key, args.tag, args.gpg_key, args.repo)
    except Failure as error:
        print(f"sign_release: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
