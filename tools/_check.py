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


def source_files(dirs: Iterable[str], suffixes: Iterable[str] | None,
                 skip: Iterable[str] = ()) -> Iterator[tuple[str, str]]:
    """Each file under ``dirs`` (of ROOT) with one of ``suffixes``, or any
    file when ``suffixes`` is None, in order: its path from ROOT and its
    text. A file is left out when ``skip`` holds its path from ROOT or the
    name of a folder it is in."""
    wanted = None if suffixes is None else set(suffixes)
    skip = set(skip)
    for d in dirs:
        for path in sorted((ROOT / d).rglob("*")):
            if (wanted is not None and path.suffix not in wanted) or not path.is_file():
                continue
            rel = path.relative_to(ROOT)
            if rel.as_posix() in skip or skip & set(rel.parts[:-1]):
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


def in_number(text: str, pos: int) -> bool:
    """Whether the ``'`` at ``pos`` is inside a number (1'000, 0xFF'FF), not
    the start of a character (u'.', L'x')."""
    k = pos
    while k and (text[k - 1].isalnum() or text[k - 1] in "_'"):
        k -= 1
    return k < pos and text[k].isdigit()


def blank(text: str, strings: bool = True) -> str:
    """``text`` with its comments blanked, and the insides of its strings and
    characters too unless ``strings`` is False; lengths and lines kept."""
    out = list(text)
    i, n = 0, len(text)

    def clear(a: int, b: int, comment: bool = False) -> None:
        if not comment and not strings:
            return  # a string's inside, kept
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        c = text[i]
        if text.startswith("//", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            clear(i, end, comment=True)
            i = end
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            clear(i, end, comment=True)
            i = end
        elif c == "R" and text.startswith('R"', i) and not (i and (text[i - 1].isalnum() or text[i - 1] == "_")):
            open_paren = text.find("(", i + 2)
            delim = text[i + 2:open_paren]
            end = text.find(")" + delim + '"', open_paren)
            end = n if end < 0 else end + len(delim) + 2
            clear(i + 2, end - 1)
            i = end
        elif c in "\"'":
            if c == "'" and in_number(text, i):
                i += 1  # a digit separator, 1'000
                continue
            # A string ends at its line's end at the latest: a quote that
            # opens none (JavaScript's /'/g) blanks no more than that line.
            k = i + 1
            while k < n and text[k] != c and text[k] != "\n":
                k += 2 if text[k] == "\\" else 1
            clear(i + 1, k)
            i = k + 1
        else:
            i += 1
    return "".join(out)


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
