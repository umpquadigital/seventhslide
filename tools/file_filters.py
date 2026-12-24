#!/usr/bin/env python3
"""Check that a file chooser's formats are not written out in QML.

Which files a picture, a video or a sound is made from is C++'s list
(``media_extensions`` in src/core/db/media_kind.cpp): a file chooser offers
them as ``session.media.mediaFilePatterns(kind)``. A filter that writes them
out (``"Videos (*.mp4 *.mov)"``) is a second copy, which offers what the
library refuses and leaves out what it takes. This fails on any ``*.ext`` in
src/ui's QML and JavaScript, unless ALLOWED names it for that file: the few
formats (a ZIP export, a font, a song) that no list in C++ keeps for a
chooser. An extension of an entry that matches nothing fails too. Comments
are not read.

    python3 tools/file_filters.py    # exit 1 and list each one found
"""
from __future__ import annotations

import re
import sys

from _check import blank, problem_at, report, source_files, unused

# (file, the extensions it may write, never a media kind's): why they are its own.
ALLOWED = {
    ("src/ui/operator/SongsTab.qml", "xml txt cho crd chopro chordpro chord pro usr bin"):
        "the song files the importers read, each of which says what it is; the filters only narrow the list",
    ("src/ui/settings/AppSettingsDialog.qml", "ttf otf ttc otc"):
        "the font files a family is added from",
    ("src/ui/settings/AppSettingsDialog.qml", "xml"):
        "a Bible's one format",
    ("src/ui/dialogs/ServiceExportPage.qml", "zip"):
        "the one file a service is exported to",
    ("src/ui/dialogs/ExportImagesDialog.qml", "zip"):
        "the one file the pictures are exported to",
    ("src/ui/dialogs/ExportSongSheetsDialog.qml", "pdf"):
        "the one file the song sheets are exported to",
}

PATTERN = re.compile(r"\*\.(\w+)")


def main() -> int:
    problems = []
    used = set()
    for rel, text in source_files(["src/ui"], {".qml", ".js"}):
        for m in PATTERN.finditer(blank(text, strings=False)):
            ext = m.group(1).lower()
            allowed = [(f, exts, ext) for f, exts in ALLOWED if f == rel and ext in exts.split()]
            used.update(allowed)
            if not allowed:
                problems.append(f"{problem_at(rel, text, m.start())} ({m.group()}: a media kind's are "
                                "session.media.mediaFilePatterns(kind), any other is named in ALLOWED)")
    problems += unused("file_filters.py", [f"{f}: *.{ext}" for f, exts in ALLOWED
                                           for ext in exts.split() if (f, exts, ext) not in used])
    return report("file filters", problems)


if __name__ == "__main__":
    sys.exit(main())
