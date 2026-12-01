# Update fixtures

`releases.json` is a reply to GitHub's `GET /repos/<owner>/<repo>/releases`,
cut down to a few releases. The app takes nothing about a file from it but
its name, link and size: each file's `digest` is there because GitHub sends
one, and the app does not read it. A package's digest comes only from its
release's `SHA2-256SUMS`, signed with the release key. The tests write those
themselves, signed with a throwaway key made for the run
(`tests/signed_release.hpp`); `tests/test_app_updater.cpp` lists each package
with the SHA-256 of its tag followed by its name
(`v1.3.1seventhslide-ubuntu-24.04-amd64.deb`), so a test can publish a file
that matches without storing the file itself.
