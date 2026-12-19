#!/usr/bin/env python3
"""Contract guard: every rendered non-ASCII CJK character in UI v2 C sources must exist in pfd_aa_font.c."""
from __future__ import annotations

import re
import unittest
from pathlib import Path

FIRMWARE = Path(__file__).resolve().parents[1]
MAIN = FIRMWARE / "main"

UI_FILES = (
    "pk_shell.c",
    "airband_page.c",
    "airband_waterfall.inc",
    "airband_recordings_page.c",
    "adsb_list.c",
    "adsb_drawer.c",
    "traffic_page.c",
    "map_page.c",
    "cal_wizard.c",
    "ant_adv_page.c",
    "firmware_maintenance_page.c",
    "settings_draw.c",
    "diag_page.c",
    "search_page.c",
    "apt_detail_page.c",
    "keyboard_page.c",
    "pk_tracks_v5.c",
    "pk_tools_page.c",
    "pk_traffic_v5.c",
)


def load_font_codepoints(font_path: Path) -> set[int]:
    src = font_path.read_text(encoding="utf-8")
    return {int(m, 16) for m in re.findall(r"0x([0-9A-Fa-f]{4})\b", src)}


def find_missing_cjk_glyphs(src: str, font_cps: set[int]) -> dict[str, str]:
    """Return {char: 'U+XXXX'} for any rendered CJK literal char missing from pfd_aa_font.c."""
    code = re.sub(r"/\*.*?\*/", " ", src, flags=re.S)
    code = re.sub(r"//[^\n]*", " ", code)
    # Strip compile-time/serial diagnostic strings — never drawn on LCD.
    code = re.sub(r"_Static_assert\s*\([^;]*\);", " ", code, flags=re.S)
    code = re.sub(r"ESP_LOG[EWIDV]\s*\([^;]*\);", " ", code, flags=re.S)
    code = re.sub(r"\bf?printf\s*\([^;]*\);", " ", code, flags=re.S)
    missing: dict[str, str] = {}
    for literal in re.findall(r'"((?:\\.|[^"\\])*)"', code):
        # Decode \uXXXX escapes if present
        decoded = re.sub(
            r"\\u([0-9A-Fa-f]{4})", lambda m: chr(int(m.group(1), 16)), literal
        )
        for ch in decoded:
            cp = ord(ch)
            if cp >= 0x2E80 and cp not in font_cps:
                missing[ch] = f"U+{cp:04X}"
    return missing


class UiV2GlyphCoverageTest(unittest.TestCase):
    def test_all_ui_v2_cjk_literals_exist_in_aa_font(self) -> None:
        cps = load_font_codepoints(MAIN / "pfd_aa_font.c")
        self.assertGreater(len(cps), 300)
        for name in UI_FILES:
            with self.subTest(file=name):
                missing = find_missing_cjk_glyphs(
                    (MAIN / name).read_text(encoding="utf-8"), cps
                )
                self.assertEqual(missing, {}, f"{name} contains missing CJK glyphs: {missing}")

    def test_mutation_catches_missing_glyph(self) -> None:
        cps = load_font_codepoints(MAIN / "pfd_aa_font.c")
        # '求' (U+6C42) and '休' (U+4F11) are absent from pfd_aa_font.c
        sample = 'pk_aa_puts(fb, 800, 480, 0, 0, "请求休眠", 0, PK_AA_S);'
        missing = find_missing_cjk_glyphs(sample, cps)
        self.assertIn("求", missing)
        self.assertIn("休", missing)


if __name__ == "__main__":
    unittest.main()
