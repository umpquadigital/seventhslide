"""tools/qml_size.py: the files it fails on.

    python3 -m unittest discover -s tests/tools -p "test_*.py"
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

from qml_size import problems_in  # noqa: E402


def text(lines):
    return "x\n" * lines


class Problems(unittest.TestCase):
    def test_a_short_file_passes(self):
        self.assertEqual(problems_in([("a.qml", text(10))], {}, 10), [])

    def test_a_long_file_fails(self):
        self.assertEqual(len(problems_in([("a.qml", text(11))], {}, 10)), 1)

    def test_a_listed_file_at_its_length_passes(self):
        self.assertEqual(problems_in([("a.qml", text(20))], {"a.qml": 20}, 10), [])

    def test_a_listed_file_that_grew_fails(self):
        [problem] = problems_in([("a.qml", text(21))], {"a.qml": 20}, 10)
        self.assertIn("past the 20", problem)

    def test_a_listed_file_within_the_limit_leaves_the_list(self):
        [problem] = problems_in([("a.qml", text(10))], {"a.qml": 20}, 10)
        self.assertIn("remove it", problem)

    def test_a_listed_file_gone_leaves_the_list(self):
        [problem] = problems_in([], {"a.qml": 20}, 10)
        self.assertIn("matches nothing", problem)
