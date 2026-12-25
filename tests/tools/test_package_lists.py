"""tools/package_lists.py: the Ubuntu 26.04 deb depends on each QML module its
job installs.

    python3 -m unittest discover -s tests/tools -p "test_*.py"
"""
import contextlib
import io
import pathlib
import shutil
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

import package_lists  # noqa: E402


class QmlModules(unittest.TestCase):
    def reported(self, old: str, new: str) -> str:
        """What main() says of the tree with ``old`` in the deb's Depends made ``new``."""
        files = {rel for copies in package_lists.LISTS.values() for rel, _, _ in copies}
        with tempfile.TemporaryDirectory() as tmp:
            for rel in files | {package_lists.PACKAGING}:
                path = pathlib.Path(tmp, rel)
                path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy(package_lists.ROOT / rel, path)
            packaging = pathlib.Path(tmp, package_lists.PACKAGING)
            text = packaging.read_text(encoding="utf-8")
            self.assertIn(old, text)
            packaging.write_text(text.replace(old, new), encoding="utf-8")
            out = io.StringIO()
            with mock.patch.object(package_lists, "ROOT", pathlib.Path(tmp)), contextlib.redirect_stdout(out):
                package_lists.main()
        return out.getvalue()

    def test_a_module_the_deb_leaves_out(self):
        said = self.reported("qml6-module-qtquick-shapes, ", "")
        self.assertIn("Depends lacks qml6-module-qtquick-shapes,", said)
        self.assertIn(" 1 problem(s)", said)

    def test_a_module_only_the_deb_names(self):
        said = self.reported("qml6-module-qtquick-shapes, ",
                             "qml6-module-qtquick-shapes, qml6-module-qtquick-particles, ")
        self.assertIn("qml6-module-qtquick-particles, in the deb's Depends", said)
        self.assertIn(" 1 problem(s)", said)
