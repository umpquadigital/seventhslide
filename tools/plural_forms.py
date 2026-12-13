#!/usr/bin/env python3
"""Check that a count in what the app says is written once, with %n.

A string that counts things says so with ``%n`` and gives the count to
``qsTr()`` or ``tr()`` (``qsTr("%n file(s)", "", n)``); the English forms,
"1 file" and "3 files", are in src/i18n/seventhslide_en.ts, which the
program loads at start-up (docs/CODING.md, "Wording"). This fails on

  - a hand-made plural: "(s)", "(es)" or "(ies)" in a string with no %n,
    which shows as it is written;
  - a count written into a plural noun, ``qsTr("%1 files").arg(n)``, which
    says "1 files" (MANY_WORDS holds the words after a number that are not
    a plural noun, and ALLOWED the strings whose number is not a count);
  - a %n string given no count, or given it in the disambiguation's place
    (``qsTr("%n file(s)", n)``);
  - a pair chosen by hand, ``n === 1 ? qsTr("1 file") : ...``;
  - a %n string with no English forms in the .ts file, a form left empty,
    unfinished or still written with "(s)", a form the code no longer uses,
    and a .ts file that is not English's.

The strings read are the first argument of ``qsTr()``, ``tr()``,
``QT_TR_NOOP()`` and ``QT_TR_N_NOOP()``, and the second of ``translate()``,
``QT_TRANSLATE_NOOP()`` and ``QT_TRANSLATE_N_NOOP()``, the parts of a
string joined with ``+`` (or set side by side in C++) read as one, in the
QML, JavaScript and C++ of the folders lupdate reads (READ); a ``*_NOOP`` marks a string, so it is given its
count where it is translated. The web remote has no Qt translations: its
strings, in src/remote/web's JavaScript and HTML, are read for "(s)" only.
SKIP's files are the sync's, which words its own counts, and are not read
(nor does lupdate read them: CMakeLists.txt). CI also brings
the .ts file up to date with the code (the seventhslide_lupdate target)
and fails on any change, which a string moved to another file or class
makes. Comments are not read.

    python3 tools/plural_forms.py    # exit 1 and list each one found
"""
from __future__ import annotations

import re
import sys
import xml.etree.ElementTree as ET

from _check import ROOT, blank, line_of, report, source_files, unused

TS = "src/i18n/seventhslide_en.ts"
CALL = re.compile(r"(?<![\w.])(?:qsTr|tr|QT_TR_N?_NOOP|QT_TRANSLATE_N?_NOOP|\w+::tr"
                  r"|(?:QCoreApplication::)?translate)\s*\(")
COUNT = re.compile(r"%L?n")
HAND_MADE = re.compile(r"\w\((?:s|es|ies)\)(?!://)")
# A number written into a string, and the word after it when it ends in s.
NUMBER_WORD = re.compile(r"%L?\d+\s+([A-Za-z][\w-]*s)\b")
# Words after a number that are not a plural noun.
MANY_WORDS = {"as", "belongs", "does", "has", "is", "was", "fps", "kbps"}
# Strings whose number is not a count: why each may write a noun after it.
ALLOWED = {
    "Plays %1 shapes": "%1 is a key's name, its chord shapes",
    "The ffmpeg on this computer cannot write %1 files. Choose another format.":
        "%1 is a format's name",
}
# The folders of the targets lupdate reads (CMakeLists.txt, qt_add_translations).
READ = ["src/app", "src/ui", "src/signage", "src/render", "src/remote"]
SKIP = {
    "src/app/sync_controller.cpp",
    "src/ui/settings/SettingsSyncPanel.qml",
    "src/ui/settings/SettingsSyncState.qml",
    "src/ui/settings/AddMachineDialog.qml",
}
WEB = "src/remote/web"
# ``n === 1 ? qsTr("1 file")``: the one's form written out beside the many's.
PAIR = re.compile(r"[=!]==?\s*1\s*\?\s*(?:qsTr|tr|\w+::tr)\s*\(\s*\"[^\"]*(?<![%\w])1\s")


def call_args(text: str, code: str, start: int) -> list[str] | None:
    """The arguments of the call whose ``(`` is at ``start``, as written,
    split at the top level's commas; None for one that does not end."""
    args, depth, at = [], 0, start + 1
    for i in range(start, len(code)):
        c = code[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                args.append(text[at:i])
                return [a for a in args if a.strip()] if len(args) == 1 else args
        elif c == "," and depth == 1:
            args.append(text[at:i])
            at = i + 1
    return None


STRING = re.compile(r"\"((?:[^\"\\\n]|\\.)*)\"|'((?:[^'\\\n]|\\.)*)'")


def literal(arg: str) -> str | None:
    """The string an argument writes, its parts joined; None when it is not
    only strings (a variable, a call)."""
    rest = STRING.sub("", arg)
    if re.sub(r"[\s+]", "", rest):
        return None
    parts = [a if a is not None else b for a, b in STRING.findall(arg)]
    return "".join(parts) if parts else None


def counted_strings() -> tuple[set[str], list[str]]:
    """Every %n string in src, and what is wrong with the strings."""
    counted, problems, arg_nouns = set(), [], set()
    for rel, text in source_files(READ, {".qml", ".js", ".cpp", ".hpp", ".mm"}, skip=SKIP):
        if rel.startswith(WEB + "/"):
            continue
        code = blank(text)
        for m in CALL.finditer(code):
            args = call_args(text, code, m.end() - 1)
            if not args:
                continue
            name = m.group(0).rstrip("( \t")
            src_at = 1 if name.endswith(("translate", "QT_TRANSLATE_NOOP", "QT_TRANSLATE_N_NOOP")) else 0
            if len(args) <= src_at:
                continue
            source = literal(args[src_at])
            if source is None:
                continue
            n = line_of(text, m.start())
            if COUNT.search(source):
                counted.add(source)
                if name.endswith("NOOP"):
                    pass
                elif len(args) == src_at + 2 and literal(args[src_at + 1]) is None:
                    problems.append(f"{rel}:{n}: \"{source[:60]}\" is given its count as its "
                                    "disambiguation: the count comes third")
                elif len(args) < src_at + 3:
                    problems.append(f"{rel}:{n}: \"{source[:60]}\" counts with %n but is given no count")
            elif HAND_MADE.search(source):
                problems.append(f"{rel}:{n}: \"{source[:60]}\" is a plural made by hand: count it with %n")
            else:
                for word in NUMBER_WORD.finditer(source):
                    if word.group(1).lower() in MANY_WORDS:
                        continue
                    if source in ALLOWED:
                        arg_nouns.add(source)
                        continue
                    problems.append(f"{rel}:{n}: \"{source[:60]}\" writes a count into "
                                    f"\"{word.group(0)}\": count it with %n")
        for m in PAIR.finditer(blank(text, strings=False)):
            n = line_of(text, m.start())
            problems.append(f"{rel}:{n}: a one and a many written apart: one %n string")
    problems += unused("plural_forms.py", sorted(set(ALLOWED) - arg_nouns))
    return counted, problems


def web_problems() -> list[str]:
    """The hand-made plurals in the web remote's strings and page."""
    problems = []
    for rel, text in source_files([WEB], {".js", ".html"}):
        if rel.endswith(".html"):
            said = re.sub(r"<script\b.*?</script>|<!--.*?-->", lambda m: re.sub(r"[^\n]", " ", m.group(0)),
                          text, flags=re.S)
            found = [(m.start(), m.group(0)) for m in HAND_MADE.finditer(said)]
        else:
            code = blank(text, strings=False)
            found = [(said.start() + m.start(), m.group(0))
                     for said in re.finditer(r"`(?:[^`\\]|\\.)*`|" + STRING.pattern, code)
                     for m in HAND_MADE.finditer(said.group(0))]
        problems += [f"{rel}:{line_of(text, at)}: \"{what}\" is a plural made by hand: write each "
                     "count's form" for at, what in found]
    return problems


def ts_problems(counted: set[str]) -> list[str]:
    """What is wrong with the English forms."""
    path = ROOT / TS
    if not path.exists():
        return [f"{TS}: missing"]
    problems, known = [], set()
    root = ET.parse(path).getroot()
    if root.get("language") != "en":
        problems.append(f"{TS}: its language is \"{root.get('language')}\", not \"en\"")
    for context in root.iter("context"):
        name = context.findtext("name") or ""
        for message in context.iter("message"):
            source = message.findtext("source") or ""
            known.add(source)
            where = f"{TS}: {name}: \"{source[:60]}\""
            translation = message.find("translation")
            forms = [] if translation is None else [f.text or "" for f in translation.iter("numerusform")]
            if source not in counted:
                problems.append(f"{where} is not in the code any more")
            if message.get("numerus") != "yes" or len(forms) != 2:
                problems.append(f"{where} has not a one's form and a many's")
            elif translation is not None and translation.get("type"):
                problems.append(f"{where} is {translation.get('type')}")
            elif any(not f.strip() or HAND_MADE.search(f) for f in forms):
                problems.append(f"{where} has a form left empty or written with \"(s)\"")
    problems += [f"{TS}: \"{s[:60]}\" has no English forms (the seventhslide_lupdate target adds it)"
                 for s in sorted(counted - known)]
    return problems


def main() -> int:
    counted, problems = counted_strings()
    problems += ts_problems(counted)
    problems += web_problems()
    return report("plural forms", problems)


if __name__ == "__main__":
    sys.exit(main())
