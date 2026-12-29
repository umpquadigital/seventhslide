#!/usr/bin/env python3
"""Check that what one place owns is not written again elsewhere.

Some rules live in one place, which the rest calls: rules about content in
C++, which the views call; a rule of the views in one shared JavaScript file
(js/ListKeys.js); a rule of the C++ in one helper (library::StoreFile). A
second copy drifts from the first without any test noticing. Each entry of
RULES names a rule, the code that owns it, the folders and the files it is
checked in, and a pattern that only a copy of it would write. This fails on
every match, unless ALLOWED names the file for that rule, and on an ALLOWED
entry that matches nothing. Comments are not read, nor what is inside a string
of the C++; the views' strings and regular expressions are.
"""
import functools
import re
import sys
from typing import NamedTuple

from _check import CPP, blank, line_of, report, source_files, unused


class Rule(NamedTuple):
    name: str
    owner: str  # what to use instead
    dirs: tuple[str, ...]
    pattern: re.Pattern[str]
    suffixes: set[str] = {".qml", ".js"}


VIEWS = ("src/ui", "src/remote/web/js")
# <cctype>'s functions.
CCTYPE = (r"is(?:space|alpha|digit|alnum|upper|lower|xdigit|punct|print|cntrl|graph|blank)"
          r"|to(?:lower|upper)")

RULES = [
    Rule("a Bible reference's book part",
         "BibleLibraryController.suggestBibleBooks / withBibleBook, the remote's bible.suggestBooks "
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
         "the row's own words from C++ (model::strip_markup_tags)",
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
    Rule("a media kind's file formats",
         "session.media.mediaFilePatterns(kind) (media_extensions, src/core/db/media_kind.cpp)",
         ("src/ui",),
         # Any *.ext but those of no media kind: a song's, a font's, a Bible's, a ZIP and a PDF.
         re.compile(r"\*\.(?!(?:xml|txt|cho|crd|chopro|chordpro|chord|pro|usr|bin|[ot]t[fc]|zip|pdf)\b)\w+",
                    re.I)),
    Rule("a field's token and a new field's name",
         "the fields session's tokenFor and freshName (freeform/tokens.hpp)",
         ("src/ui/editors",),
         # A token's braces put round a name, or a name made of field- and a number.
         re.compile(r'(["\'])\{-\1|(["\'])\{\2\s*\+|(["\'])field-\3')),
    Rule("the destination kinds and how they and a stream's encoder are named",
         "destination_kind_row, the destinations editor's types() rows and a stream row's encoderText "
         "(destination_rows.hpp)",
         ("src/ui",),
         # A kind listed with its words, an encoder's name read, or a hex name skipped.
         re.compile(r'\{\s*type:\s*"(?:display|window|audio|ndi|srt|rtmp|record|syphon|bmd|vcam)"|startsWith\("lib"\)'
                    r'|\^0x\[')),
    Rule("a QR code's size",
         "controls/QrImage.qml",
         ("src/ui",),
         # The code's modules counted to size it.
         re.compile(r"\bQrCode\.extent\(")),
    Rule("a moment or a size as the app shows it",
         "DateText.dayText / momentText, and the C++ rows' size texts (media::format_file_size, "
         "the Sync page's utilization)",
         (*VIEWS, "src/signage/qml"),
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
         re.compile(r"\bselectedOrderIndex\s*(?:\+=|-=)|([\"'])TH\1\s*\+")),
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
    Rule("an editor field's default",
         "the value C++ gives with its default filled in (docs/CODING.md)",
         ("src/ui/editors",),
         # A value to fall back on, || 75 or || "linear"; || 0 and || "" guard a null. A
         # function's optional argument takes a default parameter: function open(tab = "general").
         re.compile(r'\|\|[ \t]*(?:(?!0\b)\d[\d.]*|"[^"]+")')),
    Rule("FFmpeg's log level and error words",
         "audio::quiet_ffmpeg and audio::av_error_text",
         ("src",),
         # FFmpeg's own calls. Two that set its level undo each other.
         re.compile(r"\b(?:av_log_set_level|av_strerror|av_make_error_string)\s*\("),
         CPP),
    Rule("the owner of an FFmpeg object",
         "the deleters and unique_ptrs in seventhslide/audio/ffmpeg.hpp",
         ("src",),
         # A deleter's operator() taking an AV..., Sws... or Swr... pointer; a lambda is not seen.
         re.compile(r"\boperator\(\)\s*\(\s*(?:const\s+)?(?:AV|Sws|Swr)\w*\s*(?:const\s*)?\*"),
         CPP),
    Rule("how this computer's own files are written",
         "library::StoreFile",
         ("src/core/library",),
         # A file written by hand, which may write over one found damaged or not readable.
         re.compile(r"\b(?:write_file_atomically|write_new_file_atomically|write_cache_file"
                    r"|move_file_durably|ofstream|fopen|QFile)\b"),
         CPP),
    Rule("a number from outside made an integer",
         "json::int_or, json::int_value, json::style_int or util::int_from",
         ("src",),
         # A double read from outside, cast to anything but a double or a float: undefined
         # where it does not fit.
         re.compile(r"static_cast<(?!\s*(?:double|float|qreal)\b)[^<>]*>\s*\([^;{}]*?"
                    r"(?:get<double>\(\)|\b(?:num_or|number_or|number_of)\()"),
         CPP),
    Rule("a string view made a QString",
         "QString::fromUtf8(view)",
         ("src",),
         # Its data() given, with a length, or without one and read to a NUL it may not have.
         re.compile(r"from(?:Utf8|Latin1|Local8Bit)\([^()]*\.data\(\)\s*[,)]"),
         CPP),
    Rule("a test of ASCII text",
         "util/strings.hpp (is_space, is_digit, to_lower and the rest)",
         ("src",),
         # <cctype>, whose tests follow the locale: included, a function of it called (std::isspace
         # or a bare isspace, not x.isspace or my_isspace), or one passed by name (::tolower).
         re.compile(r"#\s*include\s*<(?:cctype|ctype\.h)>"
                    rf"|(?:\bstd::|::|(?<![\w.:>]))(?:{CCTYPE})\s*\("
                    rf"|(?:\bstd::|(?<![\w:])::)(?:{CCTYPE})\b"),
         CPP),
]

# (rule name, file): why it may write the pattern.
ALLOWED: dict[tuple[str, str], str] = {
    ("a QR code's size", "src/ui/controls/QrImage.qml"): "the control that sizes them",
    ("the keys that style typed words", "src/ui/js/TextKeys.js"): "the one test of those keys",
    ("the key that saves an editor", "src/ui/controls/FooterButtons.qml"): "the one Save key",
    ("FFmpeg's log level and error words", "src/audio/ffmpeg.cpp"): "the one place for them",
    ("the owner of an FFmpeg object", "src/audio/include/seventhslide/audio/ffmpeg.hpp"): "the owners",
    ("the owner of an FFmpeg object", "src/audio/ffmpeg.cpp"): "the owners' code",
    ("how this computer's own files are written", "src/core/library/store_file.cpp"): "StoreFile",
    ("a test of ASCII text", "src/core/sync/member_list.cpp"): "the sync thread's",
}


def main() -> int:
    problems: list[str] = []
    used: set[tuple[str, str]] = set()
    code_of = functools.lru_cache(maxsize=None)(blank)  # several rules read the same files
    for rule in RULES:
        for rel, text in source_files(rule.dirs, rule.suffixes):
            found = sorted({line_of(text, m.start())
                            for m in rule.pattern.finditer(code_of(text, strings=".cpp" in rule.suffixes))})
            if found and (rule.name, rel) in ALLOWED:
                used.add((rule.name, rel))
                continue
            lines = text.split("\n")
            problems += [f"{rel}:{n}: {lines[n - 1].strip()} ({rule.name}: {rule.owner})"
                         for n in found]
    problems += unused("owned_rules.py", [f"{name}: {f}" for name, f in ALLOWED
                                          if (name, f) not in used])
    return report("owned rules", problems)


if __name__ == "__main__":
    sys.exit(main())
