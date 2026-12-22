#!/usr/bin/env python3
"""Check that docs/API.md lists the commands, sections and events the server has.

The server's schema (GET /api/v1/schema) is kept in
fixtures/remote/schema.json, which a test holds to the code. docs/API.md's
reference of commands, of sections and of events is made from that file, each
between a pair of markers:

    <!-- commands: made by tools/api_docs.py -->
    ...
    <!-- end of commands -->

and the same with ``sections`` and ``events``.

This fails when what is between them is not what the schema makes. What is
outside them is written by hand, and is not read.

    python3 tools/api_docs.py            # exit 1 and name each part that differs
    python3 tools/api_docs.py --write    # make the parts again
"""
from __future__ import annotations

import functools
import json
import re
import sys

from _check import ROOT, line_of, report

SCHEMA = ROOT / "fixtures" / "remote" / "schema.json"
DOC = ROOT / "docs" / "API.md"


def table(head: list[str], rows: list[list[str]]) -> list[str]:
    """A Markdown table's lines, with a blank one before it."""
    cells = [[cell.replace("|", "\\|") for cell in row] for row in rows]
    return ["", *("| " + " | ".join(row) + " |" for row in [head, ["---"] * len(head), *cells])]


def arg_rows(args: list[dict], path: str = "") -> list[list[str]]:
    """A row for each argument, and after a list of objects one for each thing
    an entry may hold, named by its whole path: ``authors[].name``."""
    rows = []
    for arg in args:
        name = path + arg["name"]
        kind = " or ".join(f"`{v}`" for v in arg["values"]) if "values" in arg else arg["type"]
        rows.append([f"`{name}`", kind, "yes" if arg["required"] else "no", arg["description"]])
        rows += arg_rows(arg.get("fields", []), name + "[].")
    return rows


def commands_part(schema: dict) -> str:
    """Each command under a heading: what it does, its scope, its arguments."""
    lines: list[str] = []
    for command in schema["commands"]:
        lines += [f"### `{command['name']}`", "",
                  f"{command['description']} Scope: `{command['scope']}`."]
        rows = arg_rows(command["args"])
        if rows:
            lines += table(["Argument", "Type", "Required", "Meaning"], rows)
        lines.append("")
    return "\n".join(lines)


def field_rows(fields: list[dict], path: str = "") -> list[list[str]]:
    """A row for each field, and after it one for each field inside it, named
    by its whole path: ``list[].id``, ``stacks.<id>.loop``."""
    rows = []
    for field in fields:
        name = path + field["name"]
        kind = field["type"] + (" or null" if field["nullable"] else "")
        rows.append([f"`{name}`", kind, field["description"]])
        inside = {"object[]": "[].", "map of object": ".<id>."}.get(field["type"], ".")
        rows += field_rows(field.get("fields", []), name + inside)
    return rows


def anchor(heading: str) -> str:
    """The link to a heading, as GitHub makes it: in lower case, with spaces
    as hyphens and other punctuation dropped (``item.live`` is ``#itemlive``)."""
    return "#" + re.sub(r"[^\w\- ]", "", heading.lower()).replace(" ", "-")


def entries_part(schema: dict, key: str) -> str:
    """Each of the schema's ``key`` (sections, events) under a heading: what
    it is, its scope if it has one, and its fields. One with the fields of an
    entry before it names that one instead."""
    lines: list[str] = []
    seen: list[tuple[list[dict], str]] = []
    for entry in schema[key]:
        name, fields = entry["name"], entry["fields"]
        scope = f" Scope: `{entry['scope']}`." if "scope" in entry else ""
        lines += [f"### `{name}`", "", entry["description"] + scope]
        same = next((other for known, other in seen if known == fields), None)
        if same:
            lines += ["", f"Fields: those of [`{same}`]({anchor(same)})."]
        else:
            seen.append((fields, name))
            lines += table(["Field", "Type", "Meaning"], field_rows(fields))
        lines.append("")
    return "\n".join(lines)


PARTS = {"commands": commands_part,
         "sections": functools.partial(entries_part, key="sections"),
         "events": functools.partial(entries_part, key="events")}


def remade(doc: str, schema: dict) -> tuple[str, list[str]]:
    """``doc`` with each part made from ``schema``, and a problem for each
    part that was not so already, or has no markers."""
    problems = []
    for name, make in PARTS.items():
        start = f"<!-- {name}: made by tools/api_docs.py -->\n"
        end = f"<!-- end of {name} -->"
        at, to = doc.find(start), doc.find(end)
        if at < 0 or to < at:
            problems.append(f"docs/API.md: no {name} markers")
            continue
        part = "\n" + make(schema)
        if doc[at + len(start):to] != part:
            problems.append(f"docs/API.md:{line_of(doc, at)}: the {name} are not the schema's; "
                            "run python3 tools/api_docs.py --write")
        doc = doc[:at + len(start)] + part + doc[to:]
    return doc, problems


def main() -> int:
    args = sys.argv[1:]
    if args not in ([], ["--write"]):
        print(__doc__, file=sys.stderr)
        return 2
    schema = json.loads(SCHEMA.read_text(encoding="utf-8"))
    doc = DOC.read_text(encoding="utf-8")
    made, problems = remade(doc, schema)
    if args and made != doc:
        DOC.write_text(made, encoding="utf-8")
        _, problems = remade(made, schema)
    return report("API docs", problems)


if __name__ == "__main__":
    sys.exit(main())
