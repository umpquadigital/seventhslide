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
import re
import sys

from _check import CPP, blank, problem_at, report, source_files

INVOKABLE = re.compile(r"\bQ_INVOKABLE\b[^;{(]*?\b(\w+)\s*\(")
PROPERTY = re.compile(r"\bQ_PROPERTY\s*\([^)]*?(\w+)\s+(?:READ|WRITE|MEMBER|RESET|NOTIFY|BINDABLE)\b")

# In QML and JS, comments and strings blanked.
CALL = re.compile(r"\.\s*(\w+)\s*\(")
MEMBER = re.compile(r"\.\s*(\w+)\b(?!\s*\()")
BINDING = re.compile(r"(?:^|[{;,])\s*(\w+)\s*:(?!:)", re.MULTILINE)
TARGETED = re.compile(r'^\s*property: "(\w+)"', re.MULTILINE)


def main() -> int:
    calls: set[str] = set()
    props: set[str] = set()
    for _, text in source_files(["src/ui", "src/signage/qml"], {".qml", ".js"}):
        code = blank(text)
        calls.update(CALL.findall(code))
        props.update(MEMBER.findall(code))
        props.update(BINDING.findall(code))
        props.update(TARGETED.findall(text))

    problems = []
    for rel, text in source_files(["src"], CPP):
        code = blank(text)
        # An invokable passed uncalled, as x.name, is among props.
        for pattern, used in ((INVOKABLE, calls | props), (PROPERTY, props)):
            problems += [f"{problem_at(rel, text, m.start())} (no QML uses {m[1]}: "
                         "make it plain C++, snake_case, or delete it)"
                         for m in pattern.finditer(code) if m[1] not in used]
    return report("qml api unused", problems)


if __name__ == "__main__":
    sys.exit(main())
