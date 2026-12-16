#!/usr/bin/env python3
"""Check that what the app says is in sentence case.

A button, a menu item, a card's title, a heading, a placeholder and a file
chooser's filter each start with a capital and go on in lower case
(docs/CODING.md, "Wording"). Capitals after the first word are for

  - a name the app gives one of its own windows, Settings pages, panels,
    tabs or theme tiers, as it is titled, and a product's or an example's
    name (NAMES: "Service Settings", "Libraries & Profiles");
  - a proper noun, or one of the app's states and places, anywhere
    (PROPER: "Bible", "Live", "Settings");
  - a control named in a sentence, as its label reads, in a string with a
    sentence's end or after "use" or "with" (IN_SENTENCE: "Use New to make
    one.", "or use Order");
  - an acronym, a word with a capital inside it (NDI, DeckLink), or a single
    letter other than "A".

A new sentence starts again after ``.``, ``?``, ``!``, ``…``, ``:`` or ``›``
and a space, after `` / ``, an opening quote or bracket, a line break, or a
``%1`` that starts the string.

This fails on any other capitalised word in a ``qsTr()`` string in src/ui's
and src/signage's QML and JavaScript, the parts of a string joined with
``+`` read as one; in the web remote (src/remote/web), on one in its page's
text and in the ``aria-label``, ``placeholder``, ``title`` and ``alt`` it
gives, and in a string of its JavaScript that reads as words (a capital
first and a space in it, no code); and on an entry of NAMES, PROPER or
IN_SENTENCE that nothing needs. SKIP's files are not read. Comments are not
read.

    python3 tools/ui_wording.py    # exit 1 and list each one found
"""
from __future__ import annotations

import html
import re
import sys

from _check import blank, line_of, report, source_files, unused

# Files whose wording the Sync page's owner keeps.
SKIP = {
    "src/ui/settings/SettingsSyncPanel.qml",
    "src/ui/settings/SettingsSyncState.qml",
    "src/ui/settings/AddMachineDialog.qml",
}
# Names, as they are titled. Longest first, so one inside another is not
# taken for it.
NAMES = sorted([
    # Windows, Settings pages, panels and tabs.
    "Audio Mixer",
    "Configure Programs", "Configure Signage",
    "Edit Computer", "Edit Invite",
    "Item Settings", "Program Settings", "Service Settings",
    "Libraries & Profiles", "Updates & Tools", "Web Remote",
    "Service List", "Signage Programs", "Topics & Comments",
    "Background Theme", "Bible Theme", "Media Theme", "Song Theme",
    "SeventhSlide Signage Status", "SeventhSlide Signage",
    # Theme tiers, and a setting and a button named in a sentence.
    "Output Default",
    "Pause during services", "Add a Signage Machine",
    # Products, and the example names a field shows.
    "Blackmagic Desktop Video Setup", "Blackmagic Desktop Video", "Wi-Fi",
    "Pre Multiplied Key",
    "Riverside Community", "SeventhSlide Main", "SeventhSlide Remote",
], key=len, reverse=True)
PROPER = {
    "Bible", "Bibles", "Blackmagic", "Christmas", "Freeform",
    "Thanksgiving", "Vizrt", "Zefania",
    # Units.
    "Mb",
    # The app's states and places.
    "Above", "Blank", "Freeze", "Live", "Preview", "Previous", "Settings",
    "Sync",
}
IN_SENTENCE = {
    "Add", "Animations", "Default", "Edit", "Ignore", "Import", "Line", "New", "Order",
}

QSTR = re.compile(r'qsTr\(\s*("(?:[^"\\\n]|\\.)*"(?:\s*\+\s*"(?:[^"\\\n]|\\.)*")*)')
PART = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
# Where a new sentence starts: the text's start, or after one of these.
STARTS = re.compile(r'(?:^|^%\d+\s+|[.?!…:›]\s+|\s/\s|[“"‘(«\[]|\n\s*)$')
SENTENCE_END = re.compile(r"[.?!](?:\s|$)")
NAMED = re.compile(r"\b(?:use|with)\s+$", re.IGNORECASE)
WORD = re.compile(r"[A-Za-z][A-Za-z0-9’']*")
REMOTE = "src/remote/web"
# The remote page's words: its text between tags, and what it says in
# these attributes.
HTML_SKIP = re.compile(r"<!--.*?-->|<(script|style)\b.*?</\1>|<svg\b.*?</svg>", re.S)
HTML_SAID = re.compile(r'(?<![\w-])(?:aria-label|placeholder|title|alt)="([^"]*)"|>([^<>]+)<')
# What a template's ``${...}`` holds, read as a word.
TEMPLATE_PART = re.compile(r"\$\{[^}]*\}")
WORDS_LIKE = re.compile(r"^[A-Z][^{}()\[\]=<>;#$]*\s[^{}()\[\]=<>;#$]*$")


def capitals(text: str, used: set) -> list[str]:
    """The words of ``text`` that sentence case would not capitalise; the
    allowances that let others through go in ``used``."""
    text = text.replace("\\n", "\n")
    for name in NAMES:
        if name in text:
            used.add(name)
            text = text.replace(name, "_" * len(name))
    sentence = bool(SENTENCE_END.search(text))
    found = []
    for m in WORD.finditer(text):
        word = m.group(0)
        if not word[0].isupper() or STARTS.search(text[:m.start()]):
            continue
        if (len(word) > 1 and word.isupper()) or any(c.isupper() for c in word[1:]) \
                or (len(word) == 1 and word != "A"):
            continue
        named = sentence or NAMED.search(text[:m.start()])
        if word in PROPER or (named and word in IN_SENTENCE):
            used.add(word)
            continue
        found.append(word)
    return found


def js_strings(text: str):
    """Each string of JavaScript ``text``, with where it starts: quoted, which
    ends at its line's end at the latest, or a template, which may run over
    lines and whose ``${...}`` may hold strings of its own. Comments are
    skipped; a ``//`` in a string is not one."""
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            end = text.find("\n", i)
            i = n if end < 0 else end
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            i = n if end < 0 else end + 2
        elif c in "'\"":
            k = i + 1
            while k < n and text[k] not in (c, "\n"):
                k += 2 if text[k] == "\\" else 1
            yield i, text[i + 1:k]
            i = k + 1
        elif c == "`":
            k, depth = i + 1, 0
            while k < n and (depth or text[k] != "`"):
                if text[k] == "\\":
                    k += 1
                elif text.startswith("${", k):
                    depth += 1
                    k += 1
                elif depth and text[k] == "}":
                    depth -= 1
                elif depth and text[k] in "'\"":
                    quote, k = text[k], k + 1
                    while k < n and text[k] not in (quote, "\n"):
                        k += 2 if text[k] == "\\" else 1
                k += 1
            yield i, text[i + 1:k]
            i = k + 1
        else:
            i += 1


def remote_said(rel: str, text: str):
    """What the web remote's file ``rel`` says, each with where: its page's
    text and attributes, or its JavaScript's strings that read as words."""
    if rel.endswith(".html"):
        page = HTML_SKIP.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)
        for m in HTML_SAID.finditer(page):
            said = " ".join((m.group(1) if m.group(1) is not None else m.group(2)).split())
            said = html.unescape(said)
            if said:
                yield m.start(), said
        return
    for at, said in js_strings(text):
        said = TEMPLATE_PART.sub("%1", said)
        if WORDS_LIKE.match(said):
            yield at, said


def main() -> int:
    problems, used = [], set()
    for rel, text in source_files(["src/ui", "src/signage"], {".qml", ".js"}, skip=SKIP):
        code = blank(text, strings=False)
        for m in QSTR.finditer(code):
            said = "".join(PART.findall(m.group(1)))
            words = capitals(said, used)
            if words:
                problems.append(f"{rel}:{line_of(code, m.start())}: {', '.join(words)} in \"{said}\"")
    for rel, text in source_files([REMOTE], {".html", ".js"}):
        for at, said in remote_said(rel, text):
            words = capitals(said, used)
            if words:
                problems.append(f"{rel}:{line_of(text, at)}: {', '.join(words)} in \"{said}\"")
    allowed = set(NAMES) | PROPER | IN_SENTENCE
    problems += unused("ui_wording.py", sorted(allowed - used))
    return report("ui wording", problems)


if __name__ == "__main__":
    sys.exit(main())
