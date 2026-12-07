#!/usr/bin/env python3
"""Check that ASCII text is tested with util/strings.hpp, not <cctype>.

<cctype>'s tests follow the process locale, which Qt sets from the
environment: under a single-byte locale ``std::isspace`` takes a UTF-8
continuation byte for a space and ``std::isalpha`` takes one for a letter,
and under a Turkish one ``std::tolower('I')`` is not ``'i'``. Text is tested
with ``util::is_space``, ``is_alpha``, ``is_alnum``, ``is_digit``,
``is_hex_digit``, ``to_lower`` and the rest (docs/CODING.md, "ASCII text"),
which read every byte past ASCII as none of them. This fails on
``#include <cctype>`` or ``<ctype.h>`` and on a call of one of <cctype>'s
functions, with ``std::`` or without, or one passed by its qualified name
(``::tolower``), in src/.

    python3 tools/cctype_calls.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, line_of, report, source_files, unused

SUFFIXES = {".cpp", ".hpp", ".h", ".mm"}
FUNCTIONS = r"is(?:space|alpha|digit|alnum|upper|lower|xdigit|punct|print|cntrl|graph|blank)|to(?:lower|upper)"
# A call: ``std::isspace(``, ``::isspace(`` or a bare ``isspace(``, but not
# a member (``.isspace(``) or a longer name (``util::is_space``, ``my_isspace``);
# or one passed by name, qualified (``std::transform(..., ::tolower)``).
CALL = re.compile(r"(?:\bstd::|::|(?<![\w.:>]))(?:" + FUNCTIONS + r")\s*\(|"
                  r"(?:\bstd::|(?<![\w:])::)(?:" + FUNCTIONS + r")\b")
INCLUDE = re.compile(r"#\s*include\s*<(?:cctype|ctype\.h)>")

# Files that still use <cctype>, by path, and why each may.
ALLOWED = {
    "src/core/sync/member_list.cpp": "the sync thread's",
    "src/core/sync/sync_engine_internal.hpp": "the sync thread's",
    "src/link/admin.cpp": "the sync thread's",
    "src/link/sync_node.cpp": "the sync thread's",
    "src/link/sync_settings.cpp": "the sync thread's",
}


def main() -> int:
    problems = []
    seen = set()
    for rel, text in source_files(["src"], SUFFIXES):
        # Strings and comments blanked, includes kept: an include's <...> is
        # not a string.
        code = blank(text)
        lines = text.split("\n")
        found = [m.start() for m in INCLUDE.finditer(blank(text, strings=False))]
        found += [m.start() for m in CALL.finditer(code)]
        if not found:
            continue
        if rel in ALLOWED:
            seen.add(rel)
            continue
        for pos in sorted(found):
            n = line_of(text, pos)
            problems.append(f"{rel}:{n}: {lines[n - 1].strip()} (util/strings.hpp)")
    problems += unused("cctype_calls.py", sorted(set(ALLOWED) - seen))
    return report("cctype calls", problems)


if __name__ == "__main__":
    sys.exit(main())
