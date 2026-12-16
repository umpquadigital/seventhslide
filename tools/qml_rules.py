#!/usr/bin/env python3
"""Check that a content rule C++ owns is not written again in QML or JavaScript.

Rules about content live in C++, and the views call them (docs/CODING.md,
"Content rules in C++"). Once a rule has moved, a second copy in a view
drifts from the C++ one without any test noticing; so does a rule one shared
JavaScript file owns (js/ListKeys.js). Each entry of RULES names a rule, the
code that owns it, the folders it is checked in, and a pattern that only a
copy of it would write. This fails on every match in the QML and
JavaScript of those folders, unless ALLOWED names the file for that rule, and
on an ALLOWED entry that matches nothing. Comments are not read; strings and
regular expressions are.

    python3 tools/qml_rules.py    # exit 1 and list each one found
"""
from __future__ import annotations

import re
import sys
from typing import NamedTuple

from _check import blank, line_of, report, source_files, unused


class Rule(NamedTuple):
    name: str
    owner: str  # what the views call instead
    dirs: tuple[str, ...]
    pattern: re.Pattern[str]


VIEWS = ("src/ui", "src/remote/web/js")

RULES = [
    Rule("a Bible reference's book part",
         "BibleLibraryController.suggestBibleBooks / withBibleBook, the remote's suggestBibleBooks "
         "(src/app/bible_reference.hpp)",
         VIEWS,
         # The reference's numbers after its book: \s+\d[\d\s:.-]
         re.compile(r"\\s\+\\d\[\\d\\s:")),
    Rule("a typed date or time read",
         "DateText (dateOf, parseTime, tidyPart, partsOf)",
         VIEWS,
         # Read through JavaScript's Date: parsed, or checked by its parts.
         re.compile(r"\bfromLocale(?:Date|Time)?String\b|\bDate\.parse\b"
                    r"|\.get(?:FullYear|Month|Date|Hours|Minutes)\(")),
    Rule("a song's arrangement ids and author roles",
         "SongText.nextArrangementId, unpackThemeMap and authorRoles",
         ("src/ui",),
         # An id made of "a" and a number; a role's stored key.
         re.compile(r'(["\'])a\1\s*\+|(["\'])(?:words|music|translation|arrangement)\2')),
    Rule("where a linked cue's chord sits",
         "the cues session's chordPlaces, chordAt and withChordAt (linked_chords.hpp)",
         ("src/ui",),
         # A chord name's brackets stripped, or a JSON copy of the cues.
         re.compile(r"/\[\\\[\\\]\]/|JSON\.parse\(JSON\.stringify\(\w+\.editCues")),
    Rule("where chord labels go over their words",
         "js/ChordLabels.js place()",
         ("src/ui",),
         # A label kept clear of the one before it on its line.
         re.compile(r"\b(?:freeAt|labelsFreeAt|free)\s*=\s*\w+\s*\+\s*\w+\.advanceWidth\(")),
    Rule("a cue's words without their markup",
         "the slide list's cuePlain (model::plain_text_lines)",
         VIEWS,
         # Tags stripped, or entities decoded, by a regular expression.
         re.compile(r"\.replace\(/<|/&(?:lt|gt|amp|quot|#\w+);/")),
    Rule("an editor field's largest value",
         "the range C++ gives the property: the objects' and theme's ranges, the cues' and "
         "animations' ranges",
         ("src/ui/editors",),
         # A field's maximum written as a number.
         re.compile(r"\bmaxValue:\s*\d")),
    Rule("the animation effects and their kinds",
         "the animations session's effects (canvas::AnimationEffect)",
         ("src/ui",),
         # An effect listed with its kind.
         re.compile(r'\bkind:\s*"(?:entrance|emphasis|exit)"')),
    Rule("the formats and codecs a file is converted or downloaded as",
         "ConvertText (defaultFormat, soundIsLossy, codecLabel, codecOptions) and the download "
         "session's containers and audioFormats",
         ("src/ui/dialogs",),
         # A format or codec named in a string.
         re.compile(r'"(?:aac|alac|av1|flac|h26[45]|jpg|m4a|mkv|mov|mp[34]|ogg|opus|pcm|png'
                    r'|prores|vorbis|vp9|wav|webm|webp)"')),
    Rule("a field's token and a new field's name",
         "the fields session's tokenFor and freshName (freeform/tokens.hpp)",
         ("src/ui/editors",),
         # A token's braces put round a name, or a name made of field- and a number.
         re.compile(r'(["\'])\{-\1|(["\'])\{\2\s*\+|(["\'])field-\3')),
    Rule("the destination kinds and how they and a stream's encoder are named",
         "DestinationText, the destinations editor's types() rows and a stream row's encoderText "
         "(destination_rows.hpp)",
         ("src/ui",),
         # A kind listed with its words, an encoder's name read, or a hex name skipped.
         re.compile(r'\{\s*type:\s*"(?:display|window|ndi|srt|bmd|vcam)"|startsWith\("lib"\)'
                    r'|\^0x\[')),
    Rule("a QR code's size",
         "controls/QrImage.qml",
         ("src/ui",),
         # The code's modules counted to size it.
         re.compile(r"\bQrCode\.extent\(")),
    Rule("a moment or a size as the app shows it",
         "DateText.dayText / momentText, and the C++ rows' size texts (media::format_file_size, "
         "the Sync page's utilization)",
         VIEWS,
         # A date written through JavaScript's Date, or bytes counted into units.
         re.compile(r"\.toLocale(?:Date|Time)?String\(\s*Qt\.locale\(\)\s*,\s*Locale\."
                    r"|\.toLocaleDateString\(|\b1024\s*\*\s*1024\b|/\s*1e9\b")),
    Rule("an image provider's URL",
         "the controllers' URL functions: mediaThumbUrl, slideThumbUrl, themeThumbUrl, draftUrl, "
         "gridUrl and the rest",
         VIEWS,
         # A provider's scheme written out.
         re.compile(r"\bimage:/")),
    Rule("a list key's test",
         "js/ListKeys.js (isActivate, isAdd, isDelete, isEdit, isUp)",
         ("src/ui/operator",),
         # A list's Return, Insert, Delete, F2 or Backspace read from a key event.
         re.compile(r"\bQt\.Key_(?:Return|Enter|Insert|Delete|F2|Backspace)\b")),
    Rule("the keys that style typed words",
         "js/TextKeys.js styleFlag",
         ("src/ui",),
         # Ctrl+B, Ctrl+I or Ctrl+U read from a key event, or a shortcut's.
         re.compile(r"\bQt\.Key_[BIU]\b|\bStandardKey\.(?:Bold|Italic|Underline)\b"
                    r"|[\"']Ctrl\+[BIU][\"']")),
    Rule("a song's play order and what is picked in it",
         "SongPlayOrder (song_play_order.hpp)",
         ("src/ui",),
         # A pick shifted by hand, or a theme change's code made of TH and a number.
         re.compile(r"\bselected(?:Order|Theme)Index\s*(?:\+=|-=)|([\"'])TH\1\s*\+")),
    Rule("an editor's error and what clears it",
         "the editor's EditorError (editors/shared/EditorError.qml): report, clear and form",
         ("src/ui/editors",),
         # An error written or declared by hand, or cleared by a timer.
         re.compile(r"\berrorText\s*=(?!=)|\bproperty\s+string\s+errorText\b"
                    r"|\bonTriggered:[^\n]*[eE]rror")),
    Rule("the key that saves an editor",
         "FooterButtons.saveKeyScope (WindowShell's, for a window)",
         ("src/ui",),
         # Ctrl+S read from a key event (its S, with Ctrl or not), or a shortcut's.
         re.compile(r"\bQt\.Key_S\b|\bStandardKey\.Save\b|[\"']ctrl\+s[\"']", re.I)),
]

# (rule name, file): why it may write the pattern.
ALLOWED: dict[tuple[str, str], str] = {
    ("a QR code's size", "src/ui/controls/QrImage.qml"): "the control that sizes them",
    ("the keys that style typed words", "src/ui/js/TextKeys.js"): "the one test of those keys",
    ("the key that saves an editor", "src/ui/controls/FooterButtons.qml"): "the one Save key",
}


def main() -> int:
    problems: list[str] = []
    used: set[tuple[str, str]] = set()
    for rule in RULES:
        for rel, text in source_files(rule.dirs, {".qml", ".js"}):
            found = sorted({line_of(text, m.start())
                            for m in rule.pattern.finditer(blank(text, strings=False))})
            if found and (rule.name, rel) in ALLOWED:
                used.add((rule.name, rel))
                continue
            lines = text.split("\n")
            problems += [f"{rel}:{n}: {lines[n - 1].strip()} ({rule.name}: {rule.owner})"
                         for n in found]
    problems += unused("qml_rules.py", [f"{name}: {f}" for name, f in ALLOWED
                                        if (name, f) not in used])
    return report("qml rules", problems)


if __name__ == "__main__":
    sys.exit(main())
