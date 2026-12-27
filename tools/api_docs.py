#!/usr/bin/env python3
"""Check that docs/API.md lists the commands, sections and events the server has.

The server's schema (GET /api/v1/schema) is kept in
fixtures/remote/schema.json, which a test holds to the code. docs/API.md's
tables of commands, sections and events are made from that file, each between
a pair of markers that says which of them it lists, by name or by pattern:

    <!-- commands slide.* playback.*: made by tools/api_docs.py -->
    ...
    <!-- end -->

and the same with ``sections`` and ``events``.

This fails when what is between them is not what the schema makes, and when
something in the schema is not in exactly one part. What is outside them is
written by hand, and is not read.

    python3 tools/api_docs.py            # exit 1 and name each part that differs
    python3 tools/api_docs.py --write    # make the parts again
"""
import json
import re
import sys
from fnmatch import fnmatchcase

from _check import ROOT, line_of, report

SCHEMA = ROOT / "fixtures" / "remote" / "schema.json"
DOC = ROOT / "docs" / "API.md"


def table(head: list[str], rows: list[list[str]]) -> list[str]:
    """A Markdown table's lines, with a blank one before it."""
    cells = [[cell.replace("|", "\\|") for cell in row] for row in rows]
    return ["", *("| " + " | ".join(row) + " |" for row in [head, ["---"] * len(head), *cells])]


def kind_of(value: dict) -> str:
    """An argument's or a field's type, or the few strings it may be."""
    if "values" in value:
        return ", ".join(f"`{v}`" for v in value["values"])
    return value["type"] + (" or null" if value.get("nullable") else "")


def rows_of(values: list[dict], path: str = "") -> list[tuple[str, str, str]]:
    """The name, type and meaning of each argument or field, and after it of
    each one inside it, named by its whole path: ``list[].id``,
    ``stacks.<id>.loop``. One inside an argument that may be left out ends
    in ``?``."""
    rows = []
    for value in values:
        name = path + value["name"]
        optional = "?" if path and not value.get("required", True) else ""
        rows.append((f"`{name}{optional}`", kind_of(value), value["description"]))
        inside = {"object[]": "[].", "map of object": ".<id>."}.get(value["type"], ".")
        rows += rows_of(value.get("fields", []), name + inside)
    return rows


def meanings(entries: list[dict], key: str) -> list[list[str]]:
    """A row for each argument or field of ``entries``, once however many have
    it. A name that means more than one thing says whose each meaning is, but
    for the usual meaning, when more than three have it."""
    users: dict[tuple[str, str, str], list[str]] = {}
    for entry in entries:
        for row in rows_of(entry[key]):
            users.setdefault(row, []).append(f"`{entry['name']}`")
    rows = []
    for name in dict.fromkeys(name for name, _, _ in users):
        known = sorted(((row, of) for row, of in users.items() if row[0] == name),
                       key=lambda user: -len(user[1]))
        for at, ((_, kind, meaning), of) in enumerate(known):
            usual = len(known) == 1 or (at == 0 and len(of) > 3)
            rows.append([name if usual else f"{name} of {', '.join(of)}", kind, meaning])
    return rows


def commands_part(commands: list[dict]) -> list[str]:
    """The scope they need, a table of the commands, and one of their
    arguments. The table has the scopes when they are not all the same."""
    scopes = {command["scope"] for command in commands}
    head = ["Command", "Arguments", "What it does"]
    rows = [[f"`{command['name']}`",
             ", ".join(f"`{arg['name']}{'' if arg['required'] else '?'}`"
                       for arg in command["args"]),
             command["description"]] for command in commands]
    if len(scopes) == 1:
        lines = ["", f"Scope: `{scopes.pop()}`", *table(head, rows)]
    else:
        lines = table([*head, "Scope"], [[*row, f"`{command['scope']}`"]
                                         for row, command in zip(rows, commands, strict=True)])
    rows = meanings(commands, "args")
    return lines + (table(["Argument", "Type", "Meaning"], rows) if rows else [])


def events_part(events: list[dict]) -> list[str]:
    """A table of the events, and one of the fields of their data."""
    return (table(["Event", "Data", "When"],
                  [[f"`{event['name']}`", ", ".join(f"`{f['name']}`" for f in event["fields"]),
                    event["description"]] for event in events])
            + table(["Field", "Type", "Meaning"], meanings(events, "fields")))


def sections_part(sections: list[dict]) -> list[str]:
    """Each section under a heading: what it is, and its fields. One with the
    fields of a section before it names that one instead."""
    lines: list[str] = []
    seen: list[tuple[list[dict], str]] = []
    for section in sections:
        name, fields = section["name"], section["fields"]
        lines += ["", f"### `{name}`", "", section["description"]]
        same = next((other for known, other in seen if known == fields), None)
        if same:
            lines[-1] += f" Its fields are those of [`{same}`](#{same.lower()})."
        else:
            seen.append((fields, name))
            lines += table(["Field", "Type", "Meaning"], [list(row) for row in rows_of(fields)])
    return lines


PARTS = {"commands": commands_part, "sections": sections_part, "events": events_part}
PART = re.compile(r"(<!-- (commands|sections|events) ([^:]+): made by tools/api_docs\.py -->\n)"
                  r"(.*?)(<!-- end -->)", re.DOTALL)


def remade(doc: str, schema: dict) -> tuple[str, list[str]]:
    """``doc`` with each part made from ``schema``, and a problem for each
    part that was not so already, and for each command, section or event that
    is not in exactly one part."""
    problems = []
    listed = []

    def make(part: re.Match[str]) -> str:
        start, key, patterns, body, end = part.groups()
        entries = [entry for entry in schema[key]
                   if any(fnmatchcase(entry["name"], pattern) for pattern in patterns.split())]
        listed.extend((key, entry["name"]) for entry in entries)
        made = "\n".join([*PARTS[key](entries), "", ""])
        if body != made:
            problems.append(f"docs/API.md:{line_of(doc, part.start())}: these {key} are not the "
                            "schema's; run python3 tools/api_docs.py --write")
        return start + made + end

    made = PART.sub(make, doc)
    for key in PARTS:
        for entry in schema[key]:
            count = listed.count((key, entry["name"]))
            if count != 1:
                problems.append(f"docs/API.md: {entry['name']} is in {count} of the parts made "
                                f"of {key}, not in one")
    return made, problems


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
