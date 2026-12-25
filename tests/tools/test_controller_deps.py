"""tools/controller_deps.py: a controller held that ALLOWED does not name, and
one it names that is not held.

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
import controller_deps  # noqa: E402


class Allowed(unittest.TestCase):
    def reported(self, allowed: dict[str, set[str]]) -> str:
        """What main() says of one header, which holds a MediaController."""
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp, "src/app/x_controller.hpp")
            path.parent.mkdir(parents=True)
            path.write_text("class XController {\n    MediaController& media_;\n};\n", encoding="utf-8")
            out = io.StringIO()
            with (mock.patch.object(_check, "ROOT", pathlib.Path(tmp)),
                  mock.patch.object(controller_deps, "ALLOWED", allowed), contextlib.redirect_stdout(out)):
                controller_deps.main()
        return out.getvalue()

    def test_one_held_must_be_allowed(self):
        self.assertIn("holds MediaController", self.reported({}))
        self.assertIn(" 0 problem(s)", self.reported({"x_controller.hpp": {"MediaController"}}))

    def test_one_allowed_must_be_held(self):
        said = self.reported({"x_controller.hpp": {"MediaController", "FontController"},
                              "gone.hpp": {"MediaController"}})
        self.assertIn("x_controller.hpp: FontController matches nothing", said)
        self.assertIn("gone.hpp: MediaController matches nothing", said)
        self.assertIn(" 2 problem(s)", said)
