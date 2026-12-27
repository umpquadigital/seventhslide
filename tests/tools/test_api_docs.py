"""tools/api_docs.py: the parts of docs/API.md made from the schema.

    python3 -m unittest discover -s tests/tools -p "test_*.py"
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

from api_docs import commands_part, events_part, remade, rows_of, sections_part  # noqa: E402


def field(name, kind="string", nullable=False, **more):
    return {"name": name, "type": kind, "nullable": nullable, "description": "D.", **more}


SIDE = {"name": "side", "type": "string", "required": False, "description": "Which.",
        "values": ["program", "preview"]}
SCHEMA = {
    "commands": [{"name": "a.go", "scope": "read", "description": "Go.", "args": [SIDE]},
                 {"name": "a.stop", "scope": "control", "description": "Stop.", "args": []}],
    "sections": [{"name": "lineOne", "description": "One.", "fields": [field("id")]},
                 {"name": "lineTwo", "description": "Two.", "fields": [field("id")]}],
    "events": [{"name": "item.live", "description": "Live.",
                "fields": [field("stack"), field("item", nullable=True)]}],
}
DOC = ("before\n<!-- commands a.*: made by tools/api_docs.py -->\n<!-- end -->\n"
       "between\n<!-- sections *: made by tools/api_docs.py -->\n<!-- end -->\n"
       "and\n<!-- events item.live: made by tools/api_docs.py -->\n<!-- end -->\nafter\n")


class Parts(unittest.TestCase):
    def test_a_command_is_a_row_with_its_arguments(self):
        lines = commands_part(SCHEMA["commands"])
        self.assertIn("| `a.go` | `side?` | Go. | `read` |", lines)
        self.assertIn("| `a.stop` |  | Stop. | `control` |", lines)
        self.assertIn("| `side` | `program`, `preview` | Which. |", lines)

    def test_commands_without_arguments_have_one_table(self):
        lines = commands_part(SCHEMA["commands"][1:])
        self.assertEqual(sum(line.startswith("| ---") for line in lines), 1)

    def test_commands_of_one_scope_say_it_once(self):
        self.assertEqual(commands_part(SCHEMA["commands"][1:]),
                         ["", "Scope: `control`", "", "| Command | Arguments | What it does |",
                          "| --- | --- | --- |", "| `a.stop` |  | Stop. |"])

    def test_an_argument_of_two_commands_is_explained_once(self):
        go, stop = SCHEMA["commands"]
        lines = commands_part([go, dict(stop, args=[SIDE])])
        self.assertEqual(sum(line.startswith("| `side`") for line in lines), 1)

    def test_an_argument_with_two_meanings_says_whose_each_is(self):
        go, stop = SCHEMA["commands"]
        lines = commands_part([go, dict(stop, args=[dict(SIDE, description="Other.")])])
        self.assertIn("| `side` of `a.go` | `program`, `preview` | Which. |", lines)
        self.assertIn("| `side` of `a.stop` | `program`, `preview` | Other. |", lines)

    def test_the_usual_meaning_does_not_say_whose_it_is(self):
        go, stop = SCHEMA["commands"]
        usual = [dict(go, name=f"a.{n}") for n in range(4)]
        lines = commands_part([dict(stop, args=[dict(SIDE, description="Other.")]), *usual])
        self.assertEqual([line for line in lines if line.startswith("| `side`")],
                         ["| `side` | `program`, `preview` | Which. |",
                          "| `side` of `a.stop` | `program`, `preview` | Other. |"])

    def test_an_argument_inside_a_list_is_named_by_its_path(self):
        name = {"name": "name", "type": "string", "required": True, "description": "N."}
        authors = {"name": "authors", "type": "object[]", "required": False, "description": "A.",
                   "fields": [name, SIDE]}
        self.assertEqual([row[0] for row in rows_of([authors])],
                         ["`authors`", "`authors[].name`", "`authors[].side?`"])

    def test_a_field_inside_another_is_named_by_its_path(self):
        rows = rows_of([field("list", "object[]", fields=[field("id")]),
                        field("web", "object", True, fields=[field("url", nullable=True)]),
                        field("stacks", "map of object", fields=[field("loop", "bool")])])
        self.assertEqual([row[:2] for row in rows],
                         [("`list`", "object[]"), ("`list[].id`", "string"),
                          ("`web`", "object or null"), ("`web.url`", "string or null"),
                          ("`stacks`", "map of object"), ("`stacks.<id>.loop`", "bool")])

    def test_a_bar_does_not_end_its_cell(self):
        section = {"name": "a", "description": "A.", "fields": [dict(field("b"), description="c|d")]}
        self.assertIn("| `b` | string | c\\|d |", sections_part([section]))

    def test_a_section_with_anothers_fields_names_it(self):
        self.assertEqual(sections_part(SCHEMA["sections"])[-1],
                         "Two. Its fields are those of [`lineOne`](#lineone).")

    def test_an_event_is_a_row_with_its_fields(self):
        lines = events_part(SCHEMA["events"])
        self.assertIn("| `item.live` | `stack`, `item` | Live. |", lines)
        self.assertIn("| `item` | string or null | D. |", lines)


class Remade(unittest.TestCase):
    def test_parts_out_of_date_are_named_and_made_again(self):
        made, problems = remade(DOC, SCHEMA)
        self.assertEqual(len(problems), 3)
        self.assertIn("docs/API.md:2:", problems[0])
        self.assertEqual(remade(made, SCHEMA), (made, []))

    def test_what_is_outside_the_markers_is_kept(self):
        made, _ = remade(DOC, SCHEMA)
        self.assertTrue(made.startswith("before\n"))
        self.assertIn("\nbetween\n", made)
        self.assertIn("\nand\n", made)
        self.assertTrue(made.endswith("\nafter\n"))

    def test_what_no_part_lists_fails(self):
        made, problems = remade("nothing\n", SCHEMA)
        self.assertEqual(made, "nothing\n")
        self.assertEqual(len(problems), 5)
        self.assertIn("a.go is in 0 of", problems[0])

    def test_what_two_parts_list_fails(self):
        made, _ = remade(DOC, SCHEMA)
        twice = made + "<!-- commands a.go: made by tools/api_docs.py -->\n<!-- end -->\n"
        self.assertIn("a.go is in 2 of", remade(twice, SCHEMA)[1][-1])
