#!/usr/bin/env python3
"""tools/sign_release.py, with throwaway keys made for the run: a release's
checksums are signed as minisign signs (and as the app checks), with GPG
beside it, and a draft release is signed only when its files are what its
checksums list. A stand-in gh plays GitHub.

    python3 tests/packaging/test_sign_release.py

Exits 77 (skipped) where openssl cannot make and use an Ed25519 key.
"""

from __future__ import annotations

import base64
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
SCRIPT = ROOT / "tools" / "sign_release.py"
SKIP = 77


def run(*command: str, **kwargs) -> subprocess.CompletedProcess:
    return subprocess.run(list(command), capture_output=True, text=True, check=False, **kwargs)


def sign_release(*args: str, **kwargs) -> subprocess.CompletedProcess:
    return run(sys.executable, str(SCRIPT), *args, **kwargs)


def expect(condition: bool, what: str) -> None:
    if not condition:
        raise AssertionError(what)


def openssl_works(folder: pathlib.Path) -> bool:
    key = folder / "probe.pem"
    (folder / "probe").write_bytes(b"x")
    return (run("openssl", "genpkey", "-algorithm", "ed25519", "-out", str(key)).returncode == 0
            and run("openssl", "pkeyutl", "-sign", "-rawin", "-inkey", str(key),
                    "-in", str(folder / "probe"), "-out", str(folder / "probe.sig")).returncode == 0)


def ed25519_valid(public: bytes, message: bytes, signature: bytes, folder: pathlib.Path) -> bool:
    """openssl's own check, from the raw key: not the script's."""
    der = bytes.fromhex("302a300506032b6570032100") + public
    pem = folder / "check.pem"
    pem.write_text("-----BEGIN PUBLIC KEY-----\n" + base64.b64encode(der).decode()
                   + "\n-----END PUBLIC KEY-----\n")
    (folder / "check.msg").write_bytes(message)
    (folder / "check.sig").write_bytes(signature)
    return run("openssl", "pkeyutl", "-verify", "-rawin", "-pubin", "-inkey", str(pem),
               "-in", str(folder / "check.msg"), "-sigfile", str(folder / "check.sig")).returncode == 0


def minisign_parts(text: str) -> tuple[bytes, bytes, bytes, str, bytes]:
    lines = text.split("\n")
    expect(len(lines) == 5 and lines[4] == "", "a signature file is four lines")
    expect(lines[0].startswith("untrusted comment: "), "line 1 is the untrusted comment")
    fields = base64.b64decode(lines[1], validate=True)
    expect(len(fields) == 74, "line 2 is the algorithm, the key id and the signature")
    expect(lines[2].startswith("trusted comment: "), "line 3 is the trusted comment")
    signed_comment = base64.b64decode(lines[3], validate=True)
    expect(len(signed_comment) == 64, "line 4 is the trusted comment's signature")
    return fields[:2], fields[2:10], fields[10:], lines[2][len("trusted comment: "):], signed_comment


def test_minisign(folder: pathlib.Path) -> None:
    key = folder / "release.pem"
    expect(run("openssl", "genpkey", "-algorithm", "ed25519", "-out", str(key)).returncode == 0,
           "openssl made a key")
    shown = sign_release("public-key", str(key))
    expect(shown.returncode == 0, f"public-key failed: {shown.stderr}")
    lines = shown.stdout.splitlines()
    expect(lines[0].startswith("untrusted comment: minisign public key "), "a minisign .pub first")
    public_line = lines[1]
    public_fields = base64.b64decode(public_line, validate=True)
    expect(len(public_fields) == 42 and public_fields[:2] == b"Ed", "a minisign public key")
    key_id, public = public_fields[2:10], public_fields[10:]
    expect(lines[0].endswith(key_id[::-1].hex().upper()), "the id shown as minisign shows it")
    expect(f'k_release_key = "{public_line}";' in shown.stdout, "the line for release_key.hpp")
    expect(hashlib.sha256(public).hexdigest() in shown.stdout, "the fingerprint")

    sums = folder / "SHA2-256SUMS"
    sums.write_bytes(b"0" * 64 + b"  seventhslide-ubuntu-24.04-amd64.deb\n")
    signed = sign_release("sign-file", str(key), "1.3.0-beta.2", str(sums))
    expect(signed.returncode == 0, f"sign-file failed: {signed.stderr}")
    text = (folder / "SHA2-256SUMS.sig").read_text()
    algorithm, signature_id, signature, comment, signed_comment = minisign_parts(text)
    expect(algorithm == b"ED", "prehashed, as minisign signs")
    expect(signature_id == key_id, "named by the key's id")
    expect(comment == "SeventhSlide 1.3.0-beta.2", "the version in the trusted comment")
    digest = hashlib.blake2b(sums.read_bytes(), digest_size=64).digest()
    expect(ed25519_valid(public, digest, signature, folder), "the file's signature checks out")
    expect(ed25519_valid(public, signature + comment.encode(), signed_comment, folder),
           "the trusted comment's signature checks out")
    altered = hashlib.blake2b(sums.read_bytes() + b" ", digest_size=64).digest()
    expect(not ed25519_valid(public, altered, signature, folder), "another file's does not")
    expect(not (folder / "SHA2-256SUMS.asc").exists(), "no GPG signature unless asked")

    # The real minisign, where it is installed, takes it.
    minisign = shutil.which("minisign")
    if minisign:
        checked = run(minisign, "-Vm", str(sums), "-x", str(folder / "SHA2-256SUMS.sig"),
                      "-P", public_line)
        expect(checked.returncode == 0, f"minisign refused it: {checked.stderr}")
        expect("SeventhSlide 1.3.0-beta.2" in checked.stdout, "minisign shows the comment")

    refused = sign_release("sign-file", str(key), "v1.3.0", str(sums))
    expect(refused.returncode == 1, "a tag is not a version")

    # What cannot be used is named, without a traceback.
    der = folder / "release.der"
    expect(run("openssl", "pkey", "-in", str(key), "-outform", "DER", "-out", str(der)).returncode == 0,
           "openssl wrote the key in binary")
    for pem, signed_file, named in ((der, sums, der), (key, folder / "absent", folder / "absent")):
        refused = sign_release("sign-file", str(pem), "1.3.0", str(signed_file))
        expect(refused.returncode == 1 and str(named) in refused.stderr
               and "Traceback" not in refused.stderr, f"told in a sentence: {refused.stderr}")


def test_passphrase(folder: pathlib.Path) -> None:
    key = folder / "locked.pem"
    expect(run("openssl", "genpkey", "-algorithm", "ed25519", "-aes-256-cbc", "-pass", "pass:sesame",
               "-out", str(key)).returncode == 0, "openssl made a locked key")
    sums = folder / "locked-sums"
    sums.write_bytes(b"x")
    for passphrase, works in ((b"sesame", True), (b"wrong", False), (b"\xff", False)):
        read_end, write_end = os.pipe()
        os.write(write_end, passphrase + b"\n")
        os.close(write_end)
        signed = sign_release("--passphrase-fd", str(read_end), "sign-file", str(key), "1.0.0",
                              str(sums), pass_fds=(read_end,), stdin=subprocess.DEVNULL)
        os.close(read_end)
        expect((signed.returncode == 0) == works and "Traceback" not in signed.stderr,
               f"passphrase {passphrase!r}: {signed.stderr}")

    # Ctrl+D at the prompt: with no terminal it reads standard input, at its end here.
    ended = sign_release("sign-file", str(key), "1.0.0", str(sums), stdin=subprocess.DEVNULL,
                         start_new_session=True)
    expect(ended.returncode == 1 and "no passphrase" in ended.stderr
           and "Traceback" not in ended.stderr, f"told in a sentence: {ended.stderr}")


def gpg_home(folder: pathlib.Path) -> tuple[dict[str, str], str] | None:
    """A throwaway GPG home with a key in it: its environment and the key."""
    if not shutil.which("gpg"):
        return None
    # Short: gpg-agent's socket path has a length limit.
    home = pathlib.Path(tempfile.mkdtemp(prefix="g", dir="/tmp" if os.name == "posix" else None))
    home.chmod(0o700)
    env = dict(os.environ, GNUPGHOME=str(home))
    made = run("gpg", "--batch", "--passphrase", "", "--quick-gen-key",
               "SeventhSlide test <test@example.invalid>", "ed25519", "sign", "never", env=env)
    if made.returncode != 0:
        shutil.rmtree(home, ignore_errors=True)
        return None
    listed = run("gpg", "--batch", "--with-colons", "--list-secret-keys", env=env).stdout
    fingerprint = next(line.split(":")[9] for line in listed.splitlines() if line.startswith("fpr:"))
    return env, fingerprint


def test_gpg_and_release(folder: pathlib.Path) -> None:
    key = folder / "release.pem"
    made = gpg_home(folder)
    if made is None:
        print("gpg: not installed or no key could be made; GPG and release steps skipped")
        return
    env, gpg_key = made
    try:
        sums = folder / "gpg" / "SHA2-256SUMS"
        sums.parent.mkdir()
        sums.write_bytes(b"1" * 64 + b"  a.deb\n")
        signed = sign_release("sign-file", str(key), "2.0.0", str(sums), "--gpg-key", gpg_key,
                              env=env)
        expect(signed.returncode == 0, f"sign-file with GPG failed: {signed.stderr}")
        asc = sums.with_name("SHA2-256SUMS.asc")
        expect(asc.read_text().startswith("-----BEGIN PGP SIGNATURE-----"), "an armored signature")
        expect(run("gpg", "--batch", "--verify", str(asc), str(sums), env=env).returncode == 0,
               "gpg checks it")

        # A stand-in gh: a draft release whose files are in draft/.
        draft = folder / "draft"
        draft.mkdir()
        (draft / "a.deb").write_bytes(b"a")
        (draft / "b.exe").write_bytes(b"b")
        bin_dir = folder / "bin"
        bin_dir.mkdir()
        gh = bin_dir / "gh"
        gh.write_text(f"""#!{sys.executable}
import json, pathlib, shutil, sys
draft = pathlib.Path({str(draft)!r})
state = json.loads((draft.parent / "state.json").read_text())
args = sys.argv[1:]
with open(draft.parent / "gh.log", "a") as log:
    log.write(" ".join(args) + "\\n")
if args[:2] == ["release", "view"]:
    names = sorted(p.name for p in draft.iterdir())
    print(json.dumps({{"isDraft": state["draft"], "assets": [{{"name": n}} for n in names]}}))
elif args[:2] == ["release", "download"]:
    out = pathlib.Path(args[args.index("--dir") + 1])
    shutil.copy(draft / args[args.index("--pattern") + 1], out)
elif args[:2] == ["release", "upload"]:
    for path in args[3:]:
        if not path.startswith("--") and pathlib.Path(path).is_file():
            shutil.copy(path, draft)
""")
        gh.chmod(0o755)
        env["PATH"] = str(bin_dir) + os.pathsep + env["PATH"]

        def state(is_draft: bool, listed: str) -> None:
            (folder / "state.json").write_text(json.dumps({"draft": is_draft}))
            (draft / "SHA2-256SUMS").write_text(listed)

        good = "".join(hashlib.sha256((draft / n).read_bytes()).hexdigest() + "  " + n + "\n"
                       for n in ("a.deb", "b.exe"))
        state(True, good.splitlines(keepends=True)[0])
        refused = sign_release("release", str(key), "v2.0.0", "--gpg-key", gpg_key, env=env)
        expect(refused.returncode == 1 and "not listed" in refused.stderr,
               f"a file the checksums leave out is refused: {refused.stderr}")
        state(False, good)
        refused = sign_release("release", str(key), "v2.0.0", "--gpg-key", gpg_key, env=env)
        expect(refused.returncode == 1 and "published" in refused.stderr,
               "a published release is not signed")
        state(True, good)
        done = sign_release("release", str(key), "v2.0.0", "--gpg-key", gpg_key, env=env)
        expect(done.returncode == 0, f"release failed: {done.stderr}")
        _, _, _, comment, _ = minisign_parts((draft / "SHA2-256SUMS.sig").read_text())
        expect(comment == "SeventhSlide 2.0.0", "the tag's version is signed")
        expect((draft / "SHA2-256SUMS.asc").is_file(), "the GPG signature is uploaded")
        again = sign_release("release", str(key), "v2.0.0", "--gpg-key", gpg_key, env=env)
        expect(again.returncode == 1 and "already has" in again.stderr, "a release is signed once")
    finally:
        run("gpgconf", "--kill", "gpg-agent", env=env)
        shutil.rmtree(env["GNUPGHOME"], ignore_errors=True)


def main() -> int:
    if not shutil.which("openssl"):
        print("openssl is not installed: skipped")
        return SKIP
    with tempfile.TemporaryDirectory() as work:
        folder = pathlib.Path(work)
        if not openssl_works(folder):
            print("this openssl cannot sign with an Ed25519 key (OpenSSL 3 can): skipped")
            return SKIP
        try:
            test_minisign(folder)
            test_passphrase(folder)
            test_gpg_and_release(folder)
        except AssertionError as failure:
            print(f"FAIL: {failure}", file=sys.stderr)
            return 1
    print("sign_release: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
