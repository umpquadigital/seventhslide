#!/usr/bin/env python3
"""Check that every name a C++ class shows QML is one QML uses.

A ``Q_INVOKABLE`` or ``Q_PROPERTY`` is how QML reaches C++ by name, and it
costs what plain C++ does not: a camelCase name (docs/CODING.md), arguments
turned into QVariants and back, a door a view may open. One that QML stopped
using, kept for C++ or a test that calls it directly, is plain C++ instead,
snake_case; one nothing uses is deleted. This fails on each, in src, that
nothing below uses:

- a ``Q_INVOKABLE``, called in the QML or JavaScript of src/ui or of the
  signage machine's screens (src/signage/qml) as ``x.name(``, or passed
  uncalled as ``x.name`` (``Qt.callLater(x.name)``, ``s.connect(x.name)``);
- a ``Q_PROPERTY``, in the same files: read or set as ``x.name``, or bound as
  ``name:`` (an object's binding, a key of the map createObject is given), or
  named by a ``Binding`` (``property: "name"``).

Other ways to use a name are not looked for: in QML a bare call, ``Behavior
on name``, a handler ``onNameChanged`` or the name in any other string; in
C++ the name in a string (``invokeMethod``), or QML in a raw string. A name
used in one of those ways alone is reported too: add that way to this check.

The remote does not count: its bridge calls the controllers as C++, and the
web remote sends commands by their names on the wire (remote_protocol.hpp),
never through the meta-object. Comments are not read, nor strings but a
``Binding``'s. A name is known by its spelling alone: a property ``count`` is
used wherever any ``x.count`` is.
"""
from __future__ import annotations

import re
import sys

from _check import CPP, blank, closing, line_of, report, source_files

INVOKABLE = re.compile(r"\bQ_INVOKABLE\b[^;{(]*?\b(\w+)\s*\(")
PROPERTY = re.compile(r"\bQ_PROPERTY\s*\(([^)]*)\)")
PROPERTY_WORDS = {"READ", "WRITE", "MEMBER", "RESET", "NOTIFY", "BINDABLE"}
# A class or struct with a body (not ``enum class``, not ``class X;``).
CLASS = re.compile(r"(?<!enum\s)\b(?:class|struct)\s+(?:\w+\s+)*?(\w+)\s*(?:final\s*)?(?::[^;{()]*)?\{")

# In QML and JS, comments and strings blanked.
CALL = re.compile(r"\.\s*(\w+)\s*\(")
MEMBER = re.compile(r"\.\s*(\w+)\b(?!\s*\()")
BINDING = re.compile(r"(?:^|[{;,])\s*(\w+)\s*:(?!:)", re.MULTILINE)
TARGETED = re.compile(r'^\s*property: "(\w+)"', re.MULTILINE)


def declarations() -> list[tuple[str, int, str, str, str]]:
    """(file, line, class, name, what) for each Q_INVOKABLE and Q_PROPERTY."""
    out = []
    for rel, text in source_files(["src"], CPP):
        code = blank(text)
        classes = [(m.end() - 1, closing(code, m.end() - 1), m.group(1)) for m in CLASS.finditer(code)]

        def owner(at: int) -> str:
            inside = [(start, name) for start, end, name in classes if start < at < end]
            return max(inside)[1] if inside else "?"

        for m in INVOKABLE.finditer(code):
            out.append((rel, line_of(text, m.start()), owner(m.start()), m.group(1), "Q_INVOKABLE"))
        for m in PROPERTY.finditer(code):
            words = m.group(1).split()
            head = next((i for i, w in enumerate(words) if w in PROPERTY_WORDS), len(words))
            name = re.findall(r"\w+", " ".join(words[:head]))[-1]
            out.append((rel, line_of(text, m.start()), owner(m.start()), name, "Q_PROPERTY"))
    return out


def main() -> int:
    calls: set[str] = set()
    props: set[str] = set()
    for _, text in source_files(["src/ui", "src/signage/qml"], {".qml", ".js"}):
        code = blank(text)
        calls.update(CALL.findall(code))
        props.update(MEMBER.findall(code))
        props.update(BINDING.findall(code))
        props.update(TARGETED.findall(text))

    # An invokable passed uncalled, as x.name, is among props.
    used = {"Q_INVOKABLE": calls | props, "Q_PROPERTY": props}
    problems = [f"{rel}:{n}: {cls}::{name} (a {what} no QML uses: make it plain C++, "
                f"snake_case, or delete it)"
                for rel, n, cls, name, what in declarations() if name not in used[what]]
    return report("qml api unused", problems)


if __name__ == "__main__":
    sys.exit(main())
