import shutil
import tempfile
import unittest
from pathlib import Path

from . import board_generation as bg


REPO_ROOT = Path(__file__).resolve().parents[2]


class ParseVersionMajorTest(unittest.TestCase):
    def test_parses_v_prefixed_semver(self):
        self.assertEqual(bg.parse_version_major("v4.12.0"), 4)

    def test_parses_bare_semver(self):
        self.assertEqual(bg.parse_version_major("0.9.2"), 0)

    def test_strips_tag_prefix(self):
        self.assertEqual(bg.parse_version_major("refs/tags/v4.12.0"), 4)

    def test_rejects_non_numeric_head(self):
        with self.assertRaises(ValueError):
            bg.parse_version_major("manual-esp32p4")


class SilkGenerationTest(unittest.TestCase):
    def test_v4_board_silk_is_generation_four(self):
        self.assertEqual(bg.silk_generation(bg.pcb_path_for_major(REPO_ROOT, 4)), 4)

    def test_v5_pcb_is_not_shipped_in_this_repository(self):
        # V5 设计文件不公开：仓库里 V5 只有 Gerber、BOM 和贴片坐标。
        self.assertFalse(bg.pcb_path_for_major(REPO_ROOT, 5).exists())

    def test_missing_pcb_fails(self):
        with self.assertRaises(FileNotFoundError):
            bg.silk_generation(REPO_ROOT / "hardware" / "nope" / "x.kicad_pcb")

    def test_tolerates_fullwidth_paren_after_revision(self):
        # 硬件合同测试的正则要求丝印后跟半角括号/年份，实际丝印是全角括号
        # （V4.12（2026-10-17））。正则必须容忍。
        with tempfile.NamedTemporaryFile("w", suffix=".kicad_pcb", delete=False) as fh:
            fh.write('(gr_text "V5.2（2026-11-01 投产）"\n  (effects (font (size 1 1)))\n)\n')
            path = Path(fh.name)
        try:
            self.assertEqual(bg.silk_generation(path), 5)
        finally:
            path.unlink(missing_ok=True)

    def test_missing_silk_fails(self):
        with tempfile.NamedTemporaryFile("w", suffix=".kicad_pcb", delete=False) as fh:
            fh.write('(gr_text "no revision here")\n')
            path = Path(fh.name)
        try:
            with self.assertRaises(ValueError):
                bg.silk_generation(path)
        finally:
            path.unlink(missing_ok=True)

    def test_ambiguous_revisions_fail(self):
        with tempfile.NamedTemporaryFile("w", suffix=".kicad_pcb", delete=False) as fh:
            fh.write('(gr_text "V4.12（x）")\n(gr_text "V4.13（y）")\n')
            path = Path(fh.name)
        try:
            with self.assertRaises(ValueError):
                bg.silk_generation(path)
        finally:
            path.unlink(missing_ok=True)


class MarkerGenerationTest(unittest.TestCase):
    """PCB 不在仓库里时，板代取自板子目录下的 BOARD_GENERATION 标记文件。"""

    def _root(self, marker, pcb_silk=None, major=5):
        root = Path(tempfile.mkdtemp(prefix="pk_board_gen_"))
        self.addCleanup(shutil.rmtree, root, ignore_errors=True)
        board = root / "hardware" / f"expansion-board-v{major}"
        board.mkdir(parents=True)
        if marker is not None:
            (board / bg.MARKER_NAME).write_text(marker, encoding="utf-8")
        if pcb_silk is not None:
            pcb = bg.pcb_path_for_major(root, major)
            pcb.parent.mkdir(parents=True, exist_ok=True)
            pcb.write_text(f'(gr_text "{pcb_silk}（2026-11-12）")\n', encoding="utf-8")
        return root

    def test_v5_marker_in_repo_declares_generation_five(self):
        self.assertTrue(bg.marker_path_for_major(REPO_ROOT, 5).is_file())
        self.assertEqual(bg.board_generation(REPO_ROOT, 5), 5)

    def test_marker_ignores_comment_lines(self):
        root = self._root("# 已发布硬件\nV5.3\n")
        self.assertEqual(bg.marker_generation(bg.marker_path_for_major(root, 5)), 5)

    def test_pcb_wins_over_marker(self):
        root = self._root("V5.3\n", pcb_silk="V4.12")
        self.assertEqual(bg.board_generation(root, 5), 4)

    def test_marker_without_revision_fails(self):
        root = self._root("# 忘了写板代\n")
        with self.assertRaises(ValueError):
            bg.marker_generation(bg.marker_path_for_major(root, 5))

    def test_marker_with_two_revisions_fails(self):
        root = self._root("V5.3\nV5.4\n")
        with self.assertRaises(ValueError):
            bg.marker_generation(bg.marker_path_for_major(root, 5))

    def test_missing_pcb_and_marker_fails(self):
        root = self._root(None)
        with self.assertRaises(FileNotFoundError):
            bg.board_generation(root, 5)

    def test_marker_of_other_generation_fails_pairing(self):
        # 标记写的是 4 代板，版本却是 5.x → 必须拦截。
        root = self._root("V4.12\n")
        with self.assertRaises(ValueError):
            bg.check_pairing("v5.0.0", "v5", root)


class PairingTest(unittest.TestCase):
    def test_v4_release_pairs_with_v4_profile(self):
        self.assertEqual(bg.check_pairing("v4.12.0", "v4", REPO_ROOT), 4)

    def test_v4_version_rejects_v3_profile(self):
        with self.assertRaises(ValueError):
            bg.check_pairing("v4.12.0", "v3", REPO_ROOT)

    def test_v3_legacy_stream_pairs_only_with_v3_profile(self):
        self.assertEqual(bg.check_pairing("v0.9.2", "v3", REPO_ROOT), 0)

    def test_v0_stream_rejects_v4_profile(self):
        with self.assertRaises(ValueError):
            bg.check_pairing("v0.9.2", "v4", REPO_ROOT)

    def test_new_stream_must_match_silk_generation(self):
        # 丝印注入 5，版本 major 4 → 不符即红（真实文件两者恒相等，
        # 该分支防的是「板子换丝印没换版本号」的漂移）。
        with self.assertRaises(ValueError):
            bg.check_pairing("v4.13.0", "v4", REPO_ROOT, silk_gen=5)

    def test_illegal_majors_rejected(self):
        for major in ("v1.0.0", "v2.0.0", "v3.11.0"):
            with self.subTest(version=major):
                with self.assertRaises(ValueError):
                    bg.check_pairing(major, "v3", REPO_ROOT)

    def test_v5_stream_pairs_with_v5_profile_against_marker(self):
        self.assertEqual(bg.check_pairing("v5.0.0", "v5", REPO_ROOT), 5)


if __name__ == "__main__":
    unittest.main()
