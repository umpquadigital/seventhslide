#!/usr/bin/env python3
"""Check that nothing is kept for what an earlier build made.

SeventhSlide reads only what this build writes: a library at another schema
version is refused (db/schema.hpp), and no reader keeps a fallback for a name
no build writes any more (docs/CODING.md). This fails on

* any of RETIRED, as a quoted string, in src/, tests/ or fixtures/: a test or
  fixture that writes one tests nothing, and is how a reader for it comes back;
* any of MARKERS in src/, unless ALLOWED says why it is right there: a
  ``k_legacy_`` name, or a comment justifying code by an earlier build or by
  what has always been, is how such a path comes back.
"""
import re
import sys

from _check import problem_at, report, source_files, unused

# Each name, and what says it now.
RETIRED = {
    "enable_fade": "a theme's per-context transitions",
    "fade_duration": "a theme's per-context transitions",
    "highlight_font_size": "an element's active_line",
    "dim_color": "an element's other_lines",
    "dissolve": "the transition type fade",
    "service_groups": "a service's tags",
    "text_themes": "an output's song_themes, bible_themes and media_themes",
    "quick_transitions": "a take's Fade length, take_fade_ms",
    "songbook_name": "a song's songbooks",
    "songbook_entry": "a song's songbooks",
    "user_modified": "nothing: a service's copy is its own",
    "also_play": "a row's actions",
    "page_id": "nothing: a web page row is a copy of its own",
}
QUOTED = re.compile(r'"(' + "|".join(map(re.escape, RETIRED)) + r')"')

MARKERS = ("k_legacy_", "earlier build", "pre-release", "older install",
           "always been", "have always", "has always", "always had")
MARKER = re.compile("|".join(map(re.escape, MARKERS)), re.IGNORECASE)
# Each file and the marker it may hold, and why it is right there.
ALLOWED = {
    ("src/core/db/schema.cpp", "pre-release"): "the refusal of a library a development build made",
}

SUFFIXES = {".cpp", ".hpp", ".h", ".mm", ".qml", ".js", ".mjs", ".css", ".html",
            ".json", ".txt", ".in", ".py"}


def main() -> int:
    problems = []
    for rel, text in source_files(["src", "tests", "fixtures"], SUFFIXES):
        problems += [f"{problem_at(rel, text, m.start())} (now {RETIRED[m.group(1)]})"
                     for m in QUOTED.finditer(text)]
    used = set()
    for rel, text in source_files(["src"], SUFFIXES):
        for m in MARKER.finditer(text):
            found = (rel, m.group().lower())
            if found in ALLOWED:
                used.add(found)
            else:
                problems.append(problem_at(rel, text, m.start()))
    problems += unused("retired_names.py", [f"{f}: {m}" for f, m in sorted(set(ALLOWED) - used)])
    return report("retired names", problems)


if __name__ == "__main__":
    sys.exit(main())
