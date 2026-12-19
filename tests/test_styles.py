import json
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class StylesTest(unittest.TestCase):
    def test_embedded_styles_match_their_folders(self):
        result = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "embed_styles.py"), "--check"],
            capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_embedded_logo_matches_assets(self):
        result = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "embed_logo.py"), "--check"],
            capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_every_style_is_complete(self):
        folders = [p for p in (ROOT / "styles").iterdir() if p.is_dir()]
        self.assertGreater(len(folders), 0)
        for folder in folders:
            with self.subTest(style=folder.name):
                style = json.loads((folder / "style.json").read_text("utf-8"))
                self.assertTrue(style.get("name"))
                self.assertIn("function layout(",
                              (folder / "layout.js").read_text("utf-8"))


if __name__ == "__main__":
    unittest.main()
