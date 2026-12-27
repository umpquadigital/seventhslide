"""What the tree checks share: the files they read, where a match is, what an
object or a call holds, and how they report.

``python3 tools/X.py`` runs a check, from any directory: it lists each problem
it finds and exits 1 for any. Run so, tools/ is on ``sys.path`` and the check
imports this as ``_check``.
"""
from __future__ import annotations

import pathlib
import re
from collections.abc import Iterable, Iterator

ROOT = pathlib.Path(__file__).resolve().parent.parent
# The suffixes of C++ files.
CPP = {".cpp", ".hpp", ".h", ".mm"}
# A QML file's root object: its type, at its line's start (a child's is
# indented), up to its ``{``.
ROOT_OBJECT = re.compile(r"^([A-Z]\w*)\s*\{", re.M)


def source_files(dirs: Iterable[str], suffixes: Iterable[str],
                 skip: Iterable[str] = ()) -> Iterator[tuple[str, str]]:
    """Each file under ``dirs`` (of ROOT) with one of ``suffixes``, in order:
    its path from ROOT and its text. A file is left out when ``skip`` holds
    its path from ROOT."""
    suffixes, skip = set(suffixes), set(skip)
    for d in dirs:
        for path in sorted((ROOT / d).rglob("*")):
            if path.suffix not in suffixes or not path.is_file():
                continue
            rel = path.relative_to(ROOT)
            if rel.as_posix() in skip:
                continue
            yield rel.as_posix(), path.read_text(encoding="utf-8", errors="replace")


def line_of(text: str, pos: int) -> int:
    """The line (from 1) that ``pos`` in ``text`` is on."""
    return text.count("\n", 0, pos) + 1


def problem_at(rel: str, text: str, pos: int) -> str:
    """How a problem at ``pos`` in ``text``, the file ``rel``, starts: its
    place and its line, ``src/a.cpp:12: x = 1;``."""
    n = line_of(text, pos)
    return f"{rel}:{n}: {text.split(chr(10))[n - 1].strip()}"


# What blank() reads as one piece. A quote left open ends with its line, as it
# may open none (JavaScript's /'/g).
PIECE = re.compile(r"""
    (?P<comment> //[^\n]* | /\*.*?(?:\*/|\Z) )
  | (?<!\w)R"(?P<raw> (?P<delim>[^(]*) \(.*?\) (?P=delim) )"
  | \b\d[\w']*                       # a number: its ' is no quote, 1'000
  | "(?P<string> (?:\\.|[^"\\\n])* )"?
  | '(?P<char> (?:\\.|[^'\\\n])* )'?
""", re.S | re.X)


def blank(text: str, strings: bool = True) -> str:
    """``text`` with its comments blanked, and the insides of its strings and
    characters too unless ``strings`` is False; lengths and lines kept."""
    def blanked(m: re.Match[str]) -> str:
        inside = m["comment"] or strings and (m["raw"] or m["string"] or m["char"])
        return m[0].replace(inside, re.sub(r"[^\n]", " ", inside), 1) if inside else m[0]

    return PIECE.sub(blanked, text)


def closing(code: str, at: int) -> int:
    """Where the bracket at ``at`` closes, brackets of other kinds not
    counted; the end of ``code`` when it does not."""
    opens = code[at]
    closes = {"(": ")", "[": "]", "{": "}"}[opens]
    depth = 0
    for i in range(at, len(code)):
        if code[i] == opens:
            depth += 1
        elif code[i] == closes:
            depth -= 1
            if depth == 0:
                return i
    return len(code)


def arguments(code: str, open_paren: int, shown: str | None = None) -> list[str]:
    """The arguments of the call whose ``(`` is at ``open_paren``. Its
    brackets and commas are found in ``code``; the arguments are from
    ``shown``, the same text with its strings, when that is given."""
    text = code if shown is None else shown
    end = closing(code, open_paren)
    args, depth, start = [], 0, open_paren + 1
    for i in range(start, end):
        if code[i] in "([{":
            depth += 1
        elif code[i] in ")]}":
            depth -= 1
        elif code[i] == "," and depth == 0:
            args.append(text[start:i].strip())
            start = i + 1
    last = text[start:end].strip()
    return [*args, last] if last or args else []


def own_text(code: str, brace: int, kept: str | None = None) -> str:
    """The text of the object whose ``{`` is at ``brace``, its children's
    blanked: what it sets itself. Its braces are found in ``code``; its text
    is from ``kept``, the same text with its strings, when that is given."""
    text = code if kept is None else kept
    depth, own = 0, []
    for i in range(brace, closing(code, brace)):
        if code[i] == "{":
            depth += 1
        elif code[i] == "}":
            depth -= 1
        own.append(text[i] if depth == 1 else " ")
    return "".join(own)


def built_on(bases: Iterable[tuple[str, str]], found: set[str]) -> set[str]:
    """``found`` and every type built on one of them, through others or not:
    ``bases`` holds pairs of a type and the type it is built on."""
    bases = list(bases)
    while more := {name for name, base in bases if base in found} - found:
        found = found | more
    return found


def section(text: str, heading: str) -> str:
    """The part of a Markdown ``text`` under ``heading``, to the next heading
    of its level or above. ValueError when it has none."""
    level = heading.split()[0]
    start = text.index("\n" + heading + "\n")
    end = re.compile(r"\n#{1,%d} " % len(level)).search(text, start + 1)
    return text[start:end.start() if end else len(text)]


def unused(script: str, entries: Iterable[str]) -> list[str]:
    """A problem for each of a check's allowances that ``entries`` names as
    matching nothing: one gone frees no room for another."""
    return [f"tools/{script}: ALLOWED's {e} matches nothing; remove it" for e in entries]


def report(label: str, problems: list[str]) -> int:
    """Print ``problems`` and their count; the exit status (1 for any)."""
    for problem in problems:
        print(problem)
    print(f"{label}: {len(problems)} problem(s)")
    return 1 if problems else 0
