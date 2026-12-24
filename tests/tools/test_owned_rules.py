#!/usr/bin/env python3
"""tools/owned_rules.py: which text of a file its rules read.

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
import owned_rules  # noqa: E402


class WhatIsRead(unittest.TestCase):
    def found(self, rel: str, text: str) -> bool:
        """Whether main() reports the first line of ``rel``, the one file there is."""
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp, rel)
            path.parent.mkdir(parents=True)
            path.write_text(text, encoding="utf-8")
            out = io.StringIO()
            with mock.patch.object(_check, "ROOT", pathlib.Path(tmp)), contextlib.redirect_stdout(out):
                owned_rules.main()
        return f"{rel}:1: " in out.getvalue()

    def test_a_views_strings_but_not_its_comments(self):
        self.assertTrue(self.found("src/ui/editors/X.qml", 'x: a || "linear"'))
        self.assertTrue(self.found("src/ui/js/x.js", 'const x = "image://media/1";'))
        self.assertFalse(self.found("src/ui/editors/X.qml", '// x: a || "linear"'))

    def test_the_code_of_cpp_but_neither_its_strings_nor_its_comments(self):
        self.assertTrue(self.found("src/app/x.cpp", "av_strerror(1);"))
        self.assertTrue(self.found("src/app/x.cpp", "#include <cctype>"))
        self.assertFalse(self.found("src/app/x.cpp", 'log("av_strerror(");'))
        self.assertFalse(self.found("src/app/x.cpp", "// av_strerror(1);"))


if __name__ == "__main__":
    unittest.main()
