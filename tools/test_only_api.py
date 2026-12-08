#!/usr/bin/env python3
"""Report the public API that only tests use (docs/CODING.md, Test-only API).

A public snake_case function or ``k_`` constant has a user in the program
(the camelCase names QML reaches are tools/qml_api_unused.py's). This lists,
from the headers of src/*/include and src/app, each one whose name nothing
in src uses but its own declarations and definitions:

- used only in tests/: the test should go through the API the program uses,
  or the hook should be marked as one;
- used nowhere;
- used only in its own header and the .cpp files that define it: internal
  linkage, or a private member, would do;
- marked for tests, under a ``// ---- For tests ----`` heading or with a doc
  comment that begins "For tests:", listed apart so each stays a choice.

A name is read by its spelling alone: a function's where it is called, has
its address taken, is named with its class or namespace, or is named by a
Q_PROPERTY; a constant's wherever it is. A member's name that another parsed
declaration has too, or that a standard type has (``size``, ``clear``),
counts only in files that name its class or one derived from it, or include
its header (themselves or through one header they include). Comments and
strings are not read. A name some other declaration shares is reported only
when none of them is used, so the list leaves some out but holds little that
is used.

Left out: constructors, operators, overrides, deleted functions, friends,
``detail`` namespaces, and what QML reaches (signals, slots, ``Q_INVOKABLE``
methods and a ``Q_PROPERTY``'s accessors, which tools/qml_api_unused.py
checks). So is the code the sync work owns, src/link, src/server and
seventhslide/sync, though its uses of the rest count.

It walks and blanks the tree through tools/_check.py. It never fails, so
it writes a list to read rather than _check.report's problems: to the job
summary when ``GITHUB_STEP_SUMMARY`` is set, and to standard output always.

    python3 tools/test_only_api.py
"""
from __future__ import annotations

import os
import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field

from _check import blank, line_of, source_files

HEADER_DIRS = ["src"]
SKIP_DIRS = {"link", "server", "sync"}
CODE = {".cpp", ".hpp", ".h", ".mm", ".qml", ".js", ".mjs"}
TEST_CODE = {".cpp", ".hpp", ".h", ".qml", ".js", ".mjs"}

# Member names standard types have too: such a member counts only where its
# class is named or its header included.
STD_MEMBERS = {
    "at", "back", "begin", "clear", "contains", "count", "data", "empty", "end",
    "erase", "find", "front", "get", "insert", "load", "push_back", "reset",
    "size", "store", "swap", "value", "wait", "lock", "unlock", "start", "stop",
    "run", "close", "open", "read", "write", "name", "id", "text", "kind", "type",
    "update", "apply", "set", "add", "remove", "take", "push", "pop", "next",
    "str", "path", "key", "valid", "is_valid", "ok", "error", "message",
}
KEYWORDS = {
    "if", "for", "while", "switch", "return", "sizeof", "alignof", "decltype",
    "noexcept", "static_assert", "alignas", "requires", "throw", "catch", "new",
    "delete", "typeid", "co_return", "co_await", "co_yield", "explicit",
}
WORD = re.compile(r"[A-Za-z_]\w*")
# Where a function is used (a Q_PROPERTY's names are added apart): a
# parameter or local of the same name is not a use.
CALLED = re.compile(
    r"\b([A-Za-z_]\w*)(?=\s*(?:<[^;(){}]*>\s*)?\()|(?:::|&)\s*([A-Za-z_]\w*)")
# A call on no object, or on this one: in a class's own files, where a member
# of the same name on another object is called too.
BARE_CALLED = re.compile(
    r"(?:(?<![\w.>:])|\bthis\s*->\s*)([A-Za-z_]\w*)(?=\s*(?:<[^;(){}]*>\s*)?\()")
Q_PROPERTY = re.compile(r"\bQ_PROPERTY\s*\(([^)]*)\)")
DERIVED = re.compile(r"\b(?:class|struct)\s+(\w+)\s*(?:final\s*)?:([^;{()]*)\{")
BASE = re.compile(r"(\w+)\s*(?:<[^{}]*?>)?\s*(?:,|$)")
INCLUDE = re.compile(r'#\s*include\s*[<"]([^>"]+)[>"]')
ACCESS = re.compile(
    r"\b(public|private|protected)\s*(slots|Q_SLOTS)?\s*:(?!:)|\b(signals|Q_SIGNALS)\s*:(?!:)")
TESTS_HEADING = re.compile(r"//\s*-+\s*For tests\b", re.I)
ANY_HEADING = re.compile(r"//\s*-{2,}")
FOR_TESTS_DOC = re.compile(r"^\s*//+!?\s*(?:\*\s*)?For tests:", re.I)
CLASS_HEAD = re.compile(r"(?<!enum\s)\b(class|struct|union)\s+(?:\[\[[^\]]*\]\]\s*)?(\w+)\b(?![^;(]*\b(?:class|struct|union)\s)[^;(]*$")
NAMESPACE_HEAD = re.compile(r"\bnamespace\b\s*([\w:]*)\s*$|\bextern\s*\"\"\s*$")
# Qt's macros that end without a semicolon, blanked before a header is read.
QT_MACRO = re.compile(
    r"\b(?!Q_INVOKABLE\b|Q_SIGNALS\b|Q_SLOTS\b|Q_EMIT\b)(?:Q|QML)_[A-Z_]+\b"
    r"(?:\s*\((?:[^()]|\([^()]*\))*\))?")
CONSTANT = re.compile(r"\b(k_\w+)\s*(?:\[[^\]]*\]\s*)?(?:=|\{|$)")


@dataclass
class Decl:
    name: str
    cls: str | None
    path: str
    line: int
    kind: str  # "function" or "constant"
    marked: bool = False


@dataclass
class Scope:
    kind: str  # "ns", "class", "enum", "block"
    name: str = ""
    access: str = "public"
    detail: bool = False
    start: int = 0


def access_marks(raw: str) -> list[tuple[int, bool]]:
    """Where a section starts in ``raw``, and whether it is for tests: each
    ``// ---- ... ----`` heading (True when it says For tests)."""
    marks = []
    for m in ANY_HEADING.finditer(raw):
        marks.append((m.start(), bool(TESTS_HEADING.match(raw, m.start()))))
    return marks


def doc_says_for_tests(raw_lines: list[str], line: int) -> bool:
    """Whether the comment right above line ``line`` (from 1) begins
    "For tests:"."""
    k = line - 2
    while k >= 0 and raw_lines[k].lstrip().startswith(("//", "*", "/*")):
        k -= 1
    first = k + 1
    return first < line - 1 and bool(FOR_TESTS_DOC.match(raw_lines[first]))


def function_name(head: str) -> str | None:
    """The function ``head`` declares, if it declares one by a plain name."""
    depth = 0
    for i, c in enumerate(head):
        if c == "<":
            depth += 1
        elif c == ">" and depth:
            depth -= 1
        elif c == "(" and depth == 0:
            before = head[:i].rstrip()
            if "=" in before:
                return None  # a call that initialises a constant or member
            m = re.search(r"(~?)(\w+)$", before)
            if not m or m.group(1) or before[:m.start()].rstrip().endswith("::"):
                return None
            name = m.group(2)
            rest = before[:m.start()].strip()
            if not rest or name in KEYWORDS or name.isupper() or "operator" in before:
                return None
            if re.search(r"\b(friend|using|typedef|Q_INVOKABLE)\b", before):
                return None
            after = head[i:]
            if re.search(r"\boverride\b|\bfinal\b|=\s*delete\b", after):
                return None
            return name
    return None


def parse_header(path: str, raw: str) -> list[Decl]:
    """The public functions and constants ``path`` declares."""
    text = blank(raw)
    qml_names = {w for m in Q_PROPERTY.finditer(text) for w in WORD.findall(m.group(1))}
    text = QT_MACRO.sub(lambda m: re.sub(r"[^\n]", " ", m.group()), text)
    raw_lines = raw.split("\n")
    marks = access_marks(raw)
    decls: list[Decl] = []
    stack: list[Scope] = [Scope("ns")]
    head_start = 0
    paren = 0

    def visible() -> bool:
        if any(s.detail for s in stack) or any(s.kind in ("block", "enum") for s in stack):
            return False
        return all(s.access == "public" for s in stack if s.kind == "class")

    def marked(pos: int, line: int) -> bool:
        if doc_says_for_tests(raw_lines, line):
            return True
        top = stack[-1]
        if top.kind != "class":
            return False
        # The latest heading or access specifier in this class before pos.
        last_heading = max((m for m in marks if top.start <= m[0] < pos), default=None)
        last_access = max((m.start() for m in ACCESS.finditer(text, top.start, pos)), default=-1)
        return last_heading is not None and last_heading[1] and last_heading[0] > last_access

    def take(head_from: int, end: int) -> str:
        """The head from ``head_from`` to ``end``, its access labels applied."""
        head = text[head_from:end]
        while True:
            m = ACCESS.search(head)
            if not m or head[:m.start()].strip():
                break
            if stack[-1].kind == "class":
                # Signals and slots are QML's as much as C++'s.
                stack[-1].access = "qml" if m.group(2) or m.group(3) else m.group(1)
            head = head[m.end():]
        return head

    def record(head: str, end: int) -> None:
        if not visible():
            return
        offset = end - len(head)
        stripped = head.strip()
        if not stripped or stripped.startswith(("#", "static_assert", "using", "typedef", "friend")):
            return
        start = offset + (len(head) - len(head.lstrip()))
        line = line_of(raw, start)
        cls = next((s.name for s in reversed(stack) if s.kind == "class"), None)
        name = function_name(stripped)
        kind = "function"
        if name is None:
            m = CONSTANT.search(stripped)
            if not m or not re.search(r"\bconst(expr)?\b", stripped) or "(" in stripped[:m.start()]:
                return
            name, kind = m.group(1), "constant"
        if cls is not None and (name == cls or name in qml_names):
            return  # a constructor, or a property's accessor QML reaches
        if name != name.lower():
            return  # a camelCase name QML reaches
        decls.append(Decl(name, cls, path, line, kind, marked(start, line)))

    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == "(":
            paren += 1
        elif c == ")":
            paren = max(0, paren - 1)
        elif paren == 0 and c == ";":
            head = take(head_start, i)
            record(head, i)
            head_start = i + 1
        elif paren == 0 and c == "{":
            head = take(head_start, i)
            stripped = head.strip()
            m_ns = NAMESPACE_HEAD.search(stripped)
            m_cls = CLASS_HEAD.search(stripped)
            if m_ns and stack[-1].kind == "ns":
                name = m_ns.group(1) or ""
                stack.append(Scope("ns", name, detail=name == "" and "extern" not in stripped
                                   or "detail" in name.split("::")))
            elif re.search(r"\benum\b", stripped) and "(" not in stripped:
                stack.append(Scope("enum"))
            elif m_cls and "=" not in stripped:
                default = "private" if m_cls.group(1) == "class" else "public"
                stack.append(Scope("class", m_cls.group(2), access=default, start=i))
            else:
                record(head, i)
                stack.append(Scope("block"))
            head_start = i + 1
        elif paren == 0 and c == "}":
            if len(stack) > 1:
                stack.pop()
            head_start = i + 1
        i += 1
    return decls


def depth0_definitions(text: str) -> Counter:
    """Names declared or defined outside any class or function in ``text``
    (comments and strings blanked): ``name(`` after a type or ``Class::``."""
    found: Counter = Counter()
    depth = 0
    kinds: list[bool] = []  # True for a brace that does not count (namespace)
    head_start = 0
    for m in re.finditer(r"[{};]", text):
        c = m.group()
        if c == "{":
            head = text[head_start:m.start()]
            is_ns = bool(re.search(r"\bnamespace\b[\w:\s]*$|\bextern\s*\"\"\s*$", head))
            if depth == 0:
                count_heads(head, found)
            kinds.append(is_ns)
            if not is_ns:
                depth += 1
        elif c == "}":
            if kinds and not kinds.pop():
                depth -= 1
        elif depth == 0:
            count_heads(text[head_start:m.start()], found)
        head_start = m.end()
    return found


def count_heads(head: str, found: Counter) -> None:
    m = re.search(r"(?:^|[\s*&>:])(\w+)\s*\(", head)
    if not m:
        return
    before = head[:m.start(1)].rstrip()
    if not before or before.endswith(("=", "(", ",", "return", "{")):
        return
    found[m.group(1)] += 1


@dataclass
class Uses:
    tokens: dict[str, Counter] = field(default_factory=dict)
    calls: dict[str, Counter] = field(default_factory=dict)
    bare: dict[str, Counter] = field(default_factory=dict)
    includes: dict[str, set[str]] = field(default_factory=dict)
    reaches: dict[str, set[str]] = field(default_factory=dict)
    defs: dict[str, Counter] = field(default_factory=dict)
    derived: dict[str, set[str]] = field(default_factory=lambda: defaultdict(set))


def read_uses(dirs: list[str], suffixes: set[str]) -> Uses:
    uses = Uses()
    for path, raw in source_files(dirs, suffixes):
        text = blank(raw)
        uses.tokens[path] = Counter(WORD.findall(text))
        uses.calls[path] = Counter(a or b for a, b in CALLED.findall(text))
        uses.bare[path] = Counter(BARE_CALLED.findall(text))
        for m in Q_PROPERTY.finditer(text):
            words = WORD.findall(m.group(1))
            uses.calls[path].update(words)
            uses.bare[path].update(words)
        uses.includes[path] = {inc.rsplit("/", 1)[-1] for inc in INCLUDE.findall(raw)}
        if path.endswith((".cpp", ".hpp", ".h", ".mm")):
            uses.defs[path] = depth0_definitions(text)
            for m in DERIVED.finditer(text):
                for base in BASE.findall(m.group(2).strip()):
                    uses.derived[base].add(m.group(1))
    return uses


def main() -> int:
    decls: list[Decl] = []
    for path, raw in source_files(HEADER_DIRS, {".hpp", ".h"}):
        parts = path.split("/")
        if SKIP_DIRS & set(parts[1:-1]) or not (
                "include" in parts or parts[1] == "app"):
            continue
        decls.extend(parse_header(path, raw))

    src = read_uses(["src"], CODE)
    tests = read_uses(["tests"], TEST_CODE)

    declared_by: dict[str, set[tuple[str | None, str]]] = defaultdict(set)
    for d in decls:
        declared_by[d.name].add((d.cls, d.path))
    # Declarations the file counts below do not find: members in their
    # class, and constants.
    own_lines = Counter((d.path, d.name) for d in decls
                        if d.cls is not None or d.kind == "constant")

    # Each header's includes, by file name; a file "reaches" a header it
    # includes or that one of its includes does.
    by_base: dict[str, set[str]] = defaultdict(set)
    for uses in (src, tests):
        for path, incs in uses.includes.items():
            by_base[path.rsplit("/", 1)[-1]] |= incs
    for uses in (src, tests):
        for path, incs in uses.includes.items():
            uses.reaches[path] = set(incs).union(*(by_base.get(i, set()) for i in incs))

    def kin(cls: str) -> set[str]:
        """``cls`` and the classes derived from it, in src and tests."""
        out, todo = set(), [cls]
        while todo:
            c = todo.pop()
            if c not in out:
                out.add(c)
                todo += src.derived.get(c, set()) | tests.derived.get(c, set())
        return out

    def shared(d: Decl) -> bool:
        return d.cls is not None and (len(declared_by[d.name]) > 1 or d.name in STD_MEMBERS)

    def count(d: Decl, uses: Uses, subtract_own: bool) -> dict[str, int]:
        per_file = {}
        found = uses.calls if d.kind == "function" else uses.tokens
        names = kin(d.cls) if shared(d) and d.cls else set()
        stem = d.path.rsplit("/", 1)[-1].rsplit(".", 1)[0]
        for path, toks in found.items():
            k = toks.get(d.name, 0)
            if not k:
                continue
            if not subtract_own and uses.defs.get(path, Counter()).get(d.name):
                continue  # a test's own function of that name
            if shared(d) and d.kind == "function" and (
                    path == d.path or path.endswith(f"/{stem}.cpp")):
                # The class's own files call others' members of that name too.
                k = uses.bare[path].get(d.name, 0)
            if (shared(d) and path != d.path
                    and not any(uses.tokens[path].get(c, 0) for c in names)
                    and d.path.rsplit("/", 1)[-1] not in uses.reaches[path]):
                continue
            k -= uses.defs.get(path, Counter()).get(d.name, 0)
            if subtract_own:
                k -= own_lines.get((path, d.name), 0)
            if k > 0:
                per_file[path] = k
        return per_file

    def defining_files(d: Decl) -> set[str]:
        return {p for p, defs in src.defs.items() if defs.get(d.name) and p.endswith(".cpp")}

    groups: dict[str, list[tuple[Decl, str]]] = defaultdict(list)
    by_name: dict[str, list[Decl]] = defaultdict(list)
    for d in decls:
        by_name[d.name].append(d)
    for d in decls:
        in_src = count(d, src, True)
        in_tests = count(d, tests, False)
        label = f"{d.cls}::{d.name}" if d.cls else d.name
        where = f"{d.path}:{d.line}"
        if d.marked:
            note = f"{len(in_tests)} test file(s)" if in_tests else "no test uses it"
            if in_src:
                note += f"; also {len(in_src)} file(s) in src"
            groups["seams"].append((d, f"`{label}` ({where}): {note}"))
            continue
        if in_src:
            own = {d.path} | defining_files(d)
            if set(in_src) <= own:
                note = "; tests use it too" if in_tests else ""
                groups["own"].append((d, f"`{label}` ({where}){note}"))
            continue
        # A name another declaration shares counts as used if any is.
        if any(count(o, src, True) for o in by_name[d.name] if o is not d):
            continue
        if in_tests:
            files = ", ".join(sorted(in_tests)[:3]) + (" ..." if len(in_tests) > 3 else "")
            groups["tests"].append((d, f"`{label}` ({where}): {files}"))
        else:
            groups["none"].append((d, f"`{label}` ({where})"))

    sections = [
        ("tests", "Used only by tests"),
        ("none", "Used nowhere"),
        ("own", "Used only in its own header and .cpp"),
        ("seams", "Marked for tests"),
    ]
    out = ["## Test-only public API", ""]
    out.append(" · ".join(f"{title}: {len(groups[key])}" for key, title in sections))
    for key, title in sections:
        rows = sorted(groups[key], key=lambda r: (r[0].path, r[0].line))
        if not rows:
            continue
        out += ["", f"<details><summary>{title} ({len(rows)})</summary>", ""]
        out += [f"- {row}" for _, row in rows]
        out += ["", "</details>"]
    report = "\n".join(out) + "\n"
    print(report, end="")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write(report)
    return 0


if __name__ == "__main__":
    sys.exit(main())
