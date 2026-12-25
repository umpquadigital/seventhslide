"""tools/ui_shots_compare.py: which pixels of two shots count as changed.
Skipped where Pillow is not installed.

    python3 -m unittest discover -s tests/tools -p "test_*.py"
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent.parent / "tools"))

try:
    from PIL import Image
except ImportError as error:
    raise unittest.SkipTest("Pillow is not installed") from error

from ui_shots_compare import changed  # noqa: E402


class Changed(unittest.TestCase):
    before = Image.new("RGBA", (3, 3), (10, 20, 30, 200))

    def test_the_same_picture_has_no_changed_pixel(self):
        self.assertIsNone(changed(self.before, self.before.copy()).getbbox())

    def test_a_pixel_one_off_in_any_channel_is_changed(self):
        for color in ((11, 20, 30, 200), (10, 21, 30, 200), (10, 20, 31, 200), (10, 20, 30, 201)):
            with self.subTest(color=color):
                after = self.before.copy()
                after.putpixel((1, 2), color)
                self.assertEqual(changed(self.before, after).getbbox(), (1, 2, 2, 3))
