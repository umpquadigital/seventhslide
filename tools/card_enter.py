#!/usr/bin/env python3
"""Check that Enter in a card's field does what the card's accept does.

A card is an ``AppDialog``, or a type built on one (``AppPromptDialog``):
a file whose root is one, or one declared in a view. A field is a control
that says when Enter is pressed in it (``signal submitted``: ``DialogField``,
``NumberField``, ``FadeRows``), or a type built on one. Every field in a card
has ``onSubmitted``: the card's ``submit()``, which does nothing while the
accept is off, or the step the field is for. In a card with
no accept (``acknowledge: true``), ``onCommitted`` does too: Enter keeps what
was typed. This fails on a field that does neither. Comments are not read.

    python3 tools/card_enter.py    # exit 1 and list each one found
"""
import re
import sys

from _check import blank, closing, line_of, own_text, report, source_files

ROOT = re.compile(r"^\s*(?:pragma[^\n]*\n|import[^\n]*\n|\s)*([A-Z]\w*)\s*\{")
SAYS_ENTER = re.compile(r"\bsignal\s+submitted\s*\(")
SUBMITS = re.compile(r"\bonSubmitted\s*:")
COMMITS = re.compile(r"\bonCommitted\s*:")
NO_ACCEPT = re.compile(r"\backnowledge\s*:\s*true\b")


def built_on(roots: dict[str, str], bases: set[str]) -> set[str]:
    """Every type whose chain of roots reaches one of ``bases``."""
    found = set(bases)
    for name in roots:
        seen, at = set(), name
        while at in roots and at not in seen and at not in found:
            seen.add(at)
            at = roots[at]
        if at in found:
            found |= seen
    return found


def main() -> int:
    files = {rel: blank(text) for rel, text in source_files(["src/ui"], {".qml"})}
    texts = dict(source_files(["src/ui"], {".qml"}))
    roots = {}
    says_enter = set()
    for rel, code in files.items():
        name = rel.rsplit("/", 1)[-1][:-4]
        m = ROOT.match(code)
        if m:
            roots[name] = m.group(1)
            if SAYS_ENTER.search(own_text(code, m.end() - 1)):
                says_enter.add(name)
    cards = built_on(roots, {"AppDialog"})
    fields = built_on(roots, says_enter)
    card = re.compile(r"\b(?:" + "|".join(sorted(cards)) + r")\s*\{")
    field = re.compile(r"\b(?:" + "|".join(sorted(fields)) + r")\s*\{")

    problems = []
    for rel, code in files.items():
        m = ROOT.match(code)
        if m and m.group(1) in cards:
            spans = [m.end() - 1]
        else:
            spans = [c.end() - 1 for c in card.finditer(code)]
        seen = set()
        for brace in spans:
            no_accept = bool(NO_ACCEPT.search(own_text(code, brace)))
            for f in field.finditer(code, brace, closing(code, brace)):
                if f.start() in seen:
                    continue
                seen.add(f.start())
                own = own_text(code, f.end() - 1)
                if SUBMITS.search(own) or (no_accept and COMMITS.search(own)):
                    continue
                n = line_of(texts[rel], f.start())
                problems.append(f"{rel}:{n}: a card's field that does nothing on Enter "
                                "(onSubmitted: the card's submit())")
    return report("card enter", problems)


if __name__ == "__main__":
    sys.exit(main())
