#!/usr/bin/env python3
"""tools/api_docs.py: the parts of docs/API.md made from the schema.

    python3 -m unittest discover -s tests/tools -p "test_*.py"
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

from api_docs import commands_part, field_rows, remade, sections_part  # noqa: E402


def field(name, kind="string", nullable=False, **more):
    return {"name": name, "type": kind, "nullable": nullable, "description": "D.", **more}


SIDE = {"name": "side", "type": "string", "required": False, "description": "Which.",
        "values": ["program", "preview"]}
SCHEMA = {
    "commands": [{"name": "a.go", "scope": "read", "description": "Go.", "args": [SIDE]},
                 {"name": "a.stop", "scope": "control", "description": "Stop.", "args": []}],
    "sections": [{"name": "lineOne", "description": "One.", "fields": [field("id")]},
                 {"name": "lineTwo", "description": "Two.", "fields": [field("id")]}],
}
DOC = ("before\n<!-- commands: made by tools/api_docs.py -->\n<!-- end of commands -->\n"
       "between\n<!-- sections: made by tools/api_docs.py -->\n<!-- end of sections -->\nafter\n")


class Parts(unittest.TestCase):
    def test_an_argument_of_a_few_values_names_them(self):
        self.assertIn("| `side` | `program` or `preview` | no | Which. |", commands_part(SCHEMA))

    def test_a_command_without_arguments_has_no_table(self):
        self.assertTrue(commands_part(SCHEMA).endswith("### `a.stop`\n\nStop. Scope: `control`.\n"))

    def test_a_field_inside_another_is_named_by_its_path(self):
        rows = field_rows([field("list", "object[]", fields=[field("id")]),
                           field("web", "object", True, fields=[field("url", nullable=True)]),
                           field("stacks", "map of object", fields=[field("loop", "bool")])])
        self.assertEqual([row[:2] for row in rows],
                         [["`list`", "object[]"], ["`list[].id`", "string"],
                          ["`web`", "object or null"], ["`web.url`", "string or null"],
                          ["`stacks`", "map of object"], ["`stacks.<id>.loop`", "bool"]])

    def test_a_bar_does_not_end_its_cell(self):
        schema = {"sections": [{"name": "a", "description": "A.",
                                "fields": [dict(field("b"), description="c|d")]}]}
        self.assertIn("| c\\|d |", sections_part(schema))

    def test_a_section_with_anothers_fields_names_it(self):
        self.assertTrue(sections_part(SCHEMA).endswith(
            "### `lineTwo`\n\nTwo.\n\nFields: those of [`lineOne`](#lineone).\n"))


class Remade(unittest.TestCase):
    def test_parts_out_of_date_are_named_and_made_again(self):
        made, problems = remade(DOC, SCHEMA)
        self.assertEqual(len(problems), 2)
        self.assertIn("docs/API.md:2:", problems[0])
        self.assertEqual(remade(made, SCHEMA), (made, []))

    def test_what_is_outside_the_markers_is_kept(self):
        made, _ = remade(DOC, SCHEMA)
        self.assertTrue(made.startswith("before\n"))
        self.assertIn("\nbetween\n", made)
        self.assertTrue(made.endswith("\nafter\n"))

    def test_markers_gone_fail(self):
        made, problems = remade("nothing\n", SCHEMA)
        self.assertEqual(made, "nothing\n")
        self.assertEqual(len(problems), 2)


if __name__ == "__main__":
    unittest.main()
