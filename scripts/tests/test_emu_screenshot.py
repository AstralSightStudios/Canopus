"""The RW6 style checks depend on exact RGB values, including Paeth ties."""
import base64
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "emu"))
from ui_pages import pixel


class ScreenshotTests(unittest.TestCase):
    def test_paeth_tie_prefers_left_over_smaller_corner(self):
        # 2x2 RGB. At bottom right, red has left=84, up=0, corner=28.
        # The estimate is 56, equidistant from left and corner, residual 0.
        png = base64.b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAIAAAD91JpzAAAAFklEQVR4nGOQsWBg"
            "CPnPYnGCnYGhAQAU9gMzCFUzkgAAAABJRU5ErkJggg=="
        )
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "paeth.png"
            path.write_bytes(png)
            self.assertEqual(pixel(path, 1, 1), (84, 0, 127))
