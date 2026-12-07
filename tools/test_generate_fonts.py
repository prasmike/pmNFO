#!/usr/bin/env python3
"""Unit tests for tools/generate_fonts.py."""

import hashlib
import importlib.util
import pathlib
import sys
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
GENERATE_FONT_PATH = REPO_ROOT / "tools" / "generate_fonts.py"

spec = importlib.util.spec_from_file_location("generate_fonts", GENERATE_FONT_PATH)
generate_fonts = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generate_fonts)


class TestGenerateFonts(unittest.TestCase):
    def test_font_files_exist_and_match_expected_sha(self) -> None:
        for name, (path, expected_sha) in generate_fonts.FONT_FILES.items():
            with self.subTest(font=name):
                self.assertTrue(path.is_file(), f"Missing font file: {path}")
                actual_sha = generate_fonts.git_blob_sha(path)
                self.assertEqual(actual_sha, expected_sha)

    def test_generated_header_is_deterministic(self) -> None:
        first = generate_fonts.generate()
        second = generate_fonts.generate()
        self.assertEqual(first, second)

    def test_generated_header_has_expected_structure(self) -> None:
        header = generate_fonts.generate()
        self.assertIn("namespace pmnfo", header)
        self.assertIn("embedded_fonts", header)
        self.assertIn("vga_codepoints", header)
        self.assertIn("topaz_codepoints", header)
        self.assertIn("U'\\u0000'", header)

    def test_write_to_file(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            output = pathlib.Path(tmp) / "embedded_fonts.h"
            original_output = generate_fonts.OUTPUT
            try:
                generate_fonts.OUTPUT = output
                result = generate_fonts.main()
                self.assertEqual(result, 0)
                self.assertTrue(output.is_file())
                self.assertEqual(output.read_text(encoding="utf-8"),
                                 generate_fonts.generate())
            finally:
                generate_fonts.OUTPUT = original_output


if __name__ == "__main__":
    unittest.main()
