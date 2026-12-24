#!/usr/bin/env python3
"""Check that docs/SERVER.md names every command the server takes, and no other.

src/server/command_line.cpp has the word for each in its table
(``{Command::Join, "join"}``); docs/SERVER.md's list of them, its "The commands"
section, must show each as ``seventhslide --server WORD``. This fails on any it
leaves out, and on a ``seventhslide --server WORD`` anywhere in the doc that
names no command.

    python3 tools/server_commands.py    # exit 1 and list each one missing or unknown
"""
import re
import sys

from _check import ROOT, blank, line_of, report

COMMAND_LINE = ROOT / "src" / "server" / "command_line.cpp"
DOC = ROOT / "docs" / "SERVER.md"
COMMAND = re.compile(r'\{Command::\w+, "([^"]+)"\}')
SECTION = "## The commands"
# A command the doc runs: a word after --server, not an option or "...".
DOC_COMMAND = re.compile(r"seventhslide --server ([a-z][\w-]*)")


def commands_section(doc: str) -> str:
    """The doc's "The commands" section, up to the next heading of its level."""
    start = doc.find("\n" + SECTION + "\n")
    if start < 0:
        return ""
    end = doc.find("\n## ", start + 1)
    return doc[start:] if end < 0 else doc[start:end]


def main() -> int:
    label = "server commands"
    source = blank(COMMAND_LINE.read_text(encoding="utf-8"), strings=False)
    commands = sorted(set(COMMAND.findall(source)))
    if not commands:
        return report(label, [f"{COMMAND_LINE.relative_to(ROOT)}: no command found; "
                              "has the table changed?"])
    text = DOC.read_text(encoding="utf-8")
    doc = commands_section(text)
    if not doc:
        return report(label, [f"{DOC.relative_to(ROOT)} has no \"{SECTION}\" section"])
    problems = [f"{DOC.relative_to(ROOT)}: \"{SECTION}\" has no `seventhslide --server {c}`"
                for c in commands
                if not re.search(r"seventhslide --server " + re.escape(c) + r"\b", doc)]
    for m in DOC_COMMAND.finditer(text):
        if m.group(1) not in commands:
            n = line_of(text, m.start())
            problems.append(f"{DOC.relative_to(ROOT)}:{n}: `seventhslide --server {m.group(1)}` "
                            f"is no command of {COMMAND_LINE.relative_to(ROOT)}")
    return report(f"{label} ({len(commands)} checked)", problems)


if __name__ == "__main__":
    sys.exit(main())
