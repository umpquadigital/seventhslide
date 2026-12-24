#!/usr/bin/env python3
"""tools/_check.py, the helpers every check in tools/ walks, blanks and
reports through.

    python3 -m unittest discover -s tests/tools -p "test_*.py"
"""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

import _check  # noqa: E402
from _check import (  # noqa: E402
    arguments, blank, closing, line_of, own_text, problem_at, report, source_files, unused)


class Blank(unittest.TestCase):
    def same_shape(self, text: str, strings: bool = True) -> str:
        out = blank(text, strings=strings)
        self.assertEqual(len(out), len(text))
        self.assertEqual(out.count("\n"), text.count("\n"))
        return out

    def test_line_comment(self):
        self.assertEqual(self.same_shape("a; // b\nc;"), "a;     \nc;")

    def test_block_comment_keeps_its_lines(self):
        self.assertEqual(self.same_shape("a /* b\n c */ d"), "a     \n      d")

    def test_unclosed_block_comment_runs_to_the_end(self):
        self.assertEqual(self.same_shape("a /* b\nc"), "a     \n ")

    def test_string_insides(self):
        self.assertEqual(self.same_shape('f("a b", x)'), 'f("   ", x)')

    def test_escaped_quote_in_a_string(self):
        self.assertEqual(self.same_shape(r'"a\"b" c'), '"    " c')

    def test_comment_marks_in_a_string_are_text(self):
        text = 'u = "http://x/*y*/"; // z'
        self.assertEqual(self.same_shape(text), 'u = "' + " " * len("http://x/*y*/") + '";     ')
        self.assertEqual(self.same_shape(text, strings=False), 'u = "http://x/*y*/";     ')

    def test_quote_in_a_comment_opens_nothing(self):
        self.assertEqual(self.same_shape("// it's\nx = 'a';"), "       \nx = ' ';")

    def test_raw_string(self):
        text = 'R"(a "b" // c)" // d\nx'
        self.assertEqual(self.same_shape(text), 'R"            "     \nx')
        self.assertEqual(self.same_shape(text, strings=False), 'R"(a "b" // c)"     \nx')

    def test_raw_string_with_a_delimiter(self):
        text = 'R"js(a )" b\n// c)js" d // e'
        self.assertEqual(self.same_shape(text), 'R"' + " " * len("js(a )\" b") + "\n"
                         + " " * len("// c)js") + '" d     ')
        self.assertEqual(self.same_shape(text, strings=False), 'R"js(a )" b\n// c)js" d     ')

    def test_an_r_ending_a_name_opens_no_raw_string(self):
        self.assertEqual(self.same_shape('fooR"(x)"'), 'fooR"   "')

    def test_digit_separators(self):
        for text in ("n = 1'000; // k", "m = 0xFF'FF; // k", "b = 0b1010'0101u; // k"):
            with self.subTest(text=text):
                code = text[:text.index("//")]
                self.assertEqual(self.same_shape(text), code + " " * 4)

    def test_character_literals(self):
        self.assertEqual(self.same_shape("c = u'.'; d = L'x'; // k"), "c = u' '; d = L' ';     ")
        self.assertEqual(self.same_shape("c = '/'; d = '\\''; e"), "c = ' '; d = '  '; e")
        self.assertEqual(self.same_shape("c = u8'a'; // k", strings=False), "c = u8'a';     ")

    def test_unclosed_quote_blanks_at_most_its_line(self):
        text = 's.replace(/\'/g, "x"); // a\nnext(); // b\n'
        self.assertEqual(self.same_shape(text),
                         "s.replace(/'" + " " * len('/g, "x"); // a') + "\nnext();     \n")
        out = self.same_shape(text, strings=False)
        self.assertEqual(out.split("\n")[0], text.split("\n")[0])
        self.assertEqual(out.split("\n")[1], "next();     ")

    def test_strings_false_keeps_strings_and_blanks_comments(self):
        text = '#include "seventhslide/util/x.hpp" // why\n/* "y" */ s = "z";'
        self.assertEqual(self.same_shape(text, strings=False),
                         '#include "seventhslide/util/x.hpp"       \n          s = "z";')


class SourceFiles(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = pathlib.Path(tmp.name)
        for rel in ("a/one.py", "a/two.txt", "a/sub/three.py", "a/node_modules/four.py",
                    "a/sub/node_modules/five.py", "a/skipped.py", "a/no_suffix", "b/six.py"):
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_text(rel, encoding="utf-8")
        (root / "a" / "folder.py").mkdir()
        patch = mock.patch.object(_check, "ROOT", root)
        patch.start()
        self.addCleanup(patch.stop)

    def test_by_suffix_in_order_with_text(self):
        self.assertEqual(list(source_files(["a"], [".py"])), [
            ("a/node_modules/four.py", "a/node_modules/four.py"),
            ("a/one.py", "a/one.py"),
            ("a/skipped.py", "a/skipped.py"),
            ("a/sub/node_modules/five.py", "a/sub/node_modules/five.py"),
            ("a/sub/three.py", "a/sub/three.py"),
        ])

    def test_skip_by_folder_name_and_by_path(self):
        found = [rel for rel, _ in source_files(["a"], {".py"}, skip={"node_modules", "a/skipped.py"})]
        self.assertEqual(found, ["a/one.py", "a/sub/three.py"])

    def test_skip_names_a_folder_not_a_file(self):
        found = [rel for rel, _ in source_files(["a"], {".py"}, skip={"one.py"})]
        self.assertIn("a/one.py", found)

    def test_every_dir_given(self):
        found = [rel for rel, _ in source_files(["b", "a"], {".py"}, skip={"node_modules", "sub"})]
        self.assertEqual(found, ["b/six.py", "a/one.py", "a/skipped.py"])

    def test_no_suffixes_takes_every_file(self):
        found = [rel for rel, _ in source_files(["a"], None, skip={"node_modules", "sub"})]
        self.assertEqual(found, ["a/no_suffix", "a/one.py", "a/skipped.py", "a/two.txt"])


class LineOf(unittest.TestCase):
    def test_lines_from_one(self):
        text = "ab\ncd\n\nef"
        self.assertEqual(line_of(text, 0), 1)
        self.assertEqual(line_of(text, 2), 1)  # the newline ends its line
        self.assertEqual(line_of(text, 3), 2)
        self.assertEqual(line_of(text, 6), 3)
        self.assertEqual(line_of(text, 7), 4)


class At(unittest.TestCase):
    def test_the_line_and_its_text(self):
        text = "a;\n    b = 1;\nc;\n"
        self.assertEqual(problem_at("src/x.cpp", text, text.index("= 1")), "src/x.cpp:2: b = 1;")


class Closing(unittest.TestCase):
    def test_the_matching_bracket(self):
        code = "f(a, (b)) { [c] }"
        self.assertEqual(closing(code, 1), 8)
        self.assertEqual(closing(code, 5), 7)
        self.assertEqual(closing(code, 10), 16)
        self.assertEqual(closing(code, 12), 14)

    def test_brackets_of_other_kinds_do_not_count(self):
        self.assertEqual(closing("{ ( }", 0), 4)

    def test_unclosed_is_the_end(self):
        self.assertEqual(closing("f(a, (b)", 1), 8)


class Arguments(unittest.TestCase):
    def test_cut_at_the_calls_own_commas(self):
        self.assertEqual(arguments("f(a, g(b, c), {d, e}[0]) + h(i)", 1), ["a", "g(b, c)", "{d, e}[0]"])

    def test_none_and_an_empty_last(self):
        self.assertEqual(arguments("f( )", 1), [])
        self.assertEqual(arguments("f(a, )", 1), ["a", ""])

    def test_text_from_shown(self):
        shown = 'f("a, (b", c)'
        self.assertEqual(arguments(blank(shown), 1, shown), ['"a, (b"', "c"])


class OwnText(unittest.TestCase):
    def test_children_are_blanked(self):
        code = "A { x: 1; B { y: 2 } z: 3 } w"
        self.assertEqual(own_text(code, 2), "{ x: 1; B        } z: 3 ")

    def test_text_from_kept(self):
        kept = 'A { x: "}"; B { y: "b" } }'
        self.assertEqual(own_text(blank(kept), 2, kept), '{ x: "}"; B          } ')


class BuiltOn(unittest.TestCase):
    def test_through_other_types(self):
        bases = [("Card", "Dialog"), ("Dialog", "Item"), ("Prompt", "Card"), ("Row", "Item")]
        self.assertEqual(_check.built_on(bases, {"Dialog"}), {"Dialog", "Card", "Prompt"})

    def test_a_name_with_two_bases_and_a_ring(self):
        bases = [("Tab", "Item"), ("Tab", "Button"), ("A", "B"), ("B", "A")]
        self.assertEqual(_check.built_on(bases, {"Button"}), {"Button", "Tab"})


class RootObject(unittest.TestCase):
    def test_a_child_is_no_root(self):
        root = _check.ROOT_OBJECT
        self.assertEqual(root.search("import QtQuick\n\nItem {\n    Row {}\n}\n").group(1), "Item")
        self.assertIsNone(root.search("T.Control {\n    Row {}\n}\n"))


class Report(unittest.TestCase):
    def printed(self, label: str, problems: list) -> tuple:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = report(label, problems)
        return status, out.getvalue()

    def test_none_passes(self):
        self.assertEqual(self.printed("things", []), (0, "things: 0 problem(s)\n"))

    def test_any_fails_and_lists_them(self):
        self.assertEqual(self.printed("things", ["a:1: x", "b:2: y"]),
                         (1, "a:1: x\nb:2: y\nthings: 2 problem(s)\n"))


class Unused(unittest.TestCase):
    def test_one_problem_per_entry(self):
        self.assertEqual(unused("x.py", ["a", "b"]),
                         ["tools/x.py: ALLOWED's a matches nothing; remove it",
                          "tools/x.py: ALLOWED's b matches nothing; remove it"])
        self.assertEqual(unused("x.py", []), [])


if __name__ == "__main__":
    unittest.main()
