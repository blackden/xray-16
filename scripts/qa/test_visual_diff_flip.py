#!/usr/bin/env python3
"""Unit tests for scripts/qa/visual_diff_flip.py (FLIP, SSIM, Y-axis parity, black/flat guard)."""

import json
import os
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import visual_diff_flip as vdf


def _write_ppm(path: str, w: int, h: int, px_fn) -> None:
    buf = bytearray()
    for y in range(h):
        for x in range(w):
            r, g, b = px_fn(x, y)
            buf.extend((max(0, min(255, int(r))), max(0, min(255, int(g))), max(0, min(255, int(b)))))
    header = f"P6\n{w} {h}\n255\n".encode("ascii")
    with open(path, "wb") as fh:
        fh.write(header + buf)


def _scene_pixel(x: int, y: int) -> tuple[int, int, int]:
    # Rich asymmetric vertical + horizontal gradient with a bright HUD bar at the top
    # so Y-inversion produces a massive FLIP jump and luma std-dev is well above 5.0.
    if y < 8:
        return (230, 190, 40)
    r = (x * 7 + y * 5) % 256
    g = (y * 6 + 30) % 256
    b = (x * 4 + 60) % 256
    return (r, g, b)


class TestVisualDiffFlip(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory(prefix="xr-vdf-test-")
        self.ref_dir = os.path.join(self.tmp.name, "ref")
        self.cand_dir = os.path.join(self.tmp.name, "cand")
        self.out_dir = os.path.join(self.tmp.name, "out")
        os.makedirs(self.ref_dir, exist_ok=True)
        os.makedirs(self.cand_dir, exist_ok=True)

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_identical_images_pass_with_three_panel_png(self) -> None:
        w, h = 32, 32
        _write_ppm(os.path.join(self.ref_dir, "golden_01_zaton_day.ppm"), w, h, _scene_pixel)
        _write_ppm(os.path.join(self.cand_dir, "golden_01_zaton_day.ppm"), w, h, _scene_pixel)

        code, report = vdf.compare_dirs(self.ref_dir, self.cand_dir, self.out_dir)
        self.assertEqual(code, 0)
        self.assertTrue(report["overall_pass"])
        sc = report["scenes"][0]
        self.assertTrue(sc["pass"])
        self.assertEqual(sc["mean_flip"], 0.0)
        self.assertEqual(sc["ssim"], 1.0)
        self.assertFalse(sc["y_axis_inverted"])
        self.assertFalse(sc["black_or_flat_screen"])
        self.assertTrue(os.path.isfile(sc["heatmap_path"]))
        pw, ph, _ = vdf.decode_image(sc["heatmap_path"])
        self.assertEqual((pw, ph), (w * 3, h))

        with open(os.path.join(self.out_dir, "visual_diff.json"), "r", encoding="utf-8") as fh:
            on_disk = json.load(fh)
        self.assertEqual(on_disk["overall_pass"], True)

    def test_y_inverted_candidate_fails_with_flag(self) -> None:
        w, h = 32, 32
        _write_ppm(os.path.join(self.ref_dir, "golden_06_main_menu.ppm"), w, h, _scene_pixel)
        _write_ppm(
            os.path.join(self.cand_dir, "golden_06_main_menu.ppm"),
            w,
            h,
            lambda x, y: _scene_pixel(x, h - 1 - y),
        )

        code, report = vdf.compare_dirs(self.ref_dir, self.cand_dir, self.out_dir)
        self.assertEqual(code, 1)
        self.assertFalse(report["overall_pass"])
        sc = report["scenes"][0]
        self.assertFalse(sc["pass"])
        self.assertTrue(sc["y_axis_inverted"])
        self.assertLess(sc["y_flip_ratio"], 0.6)
        self.assertEqual(sc["mean_flip_y_flipped"], 0.0)
        self.assertFalse(sc["black_or_flat_screen"])

    def test_black_candidate_fails_luma_guard(self) -> None:
        w, h = 32, 32
        _write_ppm(os.path.join(self.ref_dir, "golden_07_hud_ammo.ppm"), w, h, _scene_pixel)
        _write_ppm(
            os.path.join(self.cand_dir, "golden_07_hud_ammo.ppm"),
            w,
            h,
            lambda _x, _y: (0, 0, 0),
        )

        code, report = vdf.compare_dirs(self.ref_dir, self.cand_dir, self.out_dir)
        self.assertEqual(code, 1)
        self.assertFalse(report["overall_pass"])
        sc = report["scenes"][0]
        self.assertFalse(sc["pass"])
        self.assertTrue(sc["black_or_flat_screen"])
        self.assertLess(sc["cand_mean_luma"], 2.0)
        self.assertGreater(sc["ref_mean_luma"], 10.0)

    def test_flat_constant_color_candidate_fails_std_guard(self) -> None:
        w, h = 32, 32
        _write_ppm(os.path.join(self.ref_dir, "golden_08_jupiter_day.ppm"), w, h, _scene_pixel)
        _write_ppm(
            os.path.join(self.cand_dir, "golden_08_jupiter_day.ppm"),
            w,
            h,
            lambda _x, _y: (128, 128, 128),
        )

        code, report = vdf.compare_dirs(self.ref_dir, self.cand_dir, self.out_dir)
        self.assertEqual(code, 1)
        self.assertFalse(report["overall_pass"])
        sc = report["scenes"][0]
        self.assertFalse(sc["pass"])
        self.assertTrue(sc["black_or_flat_screen"])
        self.assertLess(sc["cand_std_luma"], 0.5)
        self.assertGreater(sc["ref_std_luma"], 5.0)

    def test_small_shader_drift_within_thresholds_passes(self) -> None:
        w, h = 32, 32
        _write_ppm(os.path.join(self.ref_dir, "golden_09_pripyat_day.ppm"), w, h, _scene_pixel)
        _write_ppm(
            os.path.join(self.cand_dir, "golden_09_pripyat_day.ppm"),
            w,
            h,
            lambda x, y: tuple(min(255, c + 3) for c in _scene_pixel(x, y)),
        )

        code, report = vdf.compare_dirs(self.ref_dir, self.cand_dir, self.out_dir)
        self.assertEqual(code, 0)
        self.assertTrue(report["overall_pass"])
        sc = report["scenes"][0]
        self.assertTrue(sc["pass"])
        self.assertGreater(sc["mean_flip"], 0.0)
        self.assertLessEqual(sc["mean_flip"], 0.15)
        self.assertGreaterEqual(sc["ssim"], 0.85)
        self.assertFalse(sc["y_axis_inverted"])
        self.assertFalse(sc["black_or_flat_screen"])

    def test_missing_filtered_scenes_exit_1_and_write_failed_report(self) -> None:
        w, h = 32, 32
        _write_ppm(os.path.join(self.ref_dir, "golden_01_zaton_day.ppm"), w, h, _scene_pixel)
        _write_ppm(os.path.join(self.cand_dir, "golden_01_zaton_day.ppm"), w, h, _scene_pixel)
        _write_ppm(os.path.join(self.ref_dir, "golden_06_main_menu.ppm"), w, h, _scene_pixel)
        _write_ppm(os.path.join(self.cand_dir, "golden_07_hud_ammo.ppm"), w, h, _scene_pixel)

        code = vdf.main(
            [
                "--ref-dir",
                self.ref_dir,
                "--cand-dir",
                self.cand_dir,
                "--out-dir",
                self.out_dir,
                "--scene",
                "golden_01_zaton_day",
                "--scene",
                "golden_06_main_menu",
                "--scene",
                "golden_07_hud_ammo",
                "--scene",
                "golden_08_jupiter_day",
                "--scene",
                "golden_06_main_menu",
            ]
        )
        self.assertEqual(code, 1)
        json_path = os.path.join(self.out_dir, "visual_diff.json")
        self.assertTrue(os.path.isfile(json_path))
        with open(json_path, "r", encoding="utf-8") as fh:
            report = json.load(fh)
        self.assertFalse(report["overall_pass"])
        by_id = {sc["id"]: sc for sc in report["scenes"]}
        self.assertEqual(
            [sc["id"] for sc in report["scenes"]],
            [
                "golden_01_zaton_day",
                "golden_06_main_menu",
                "golden_07_hud_ammo",
                "golden_08_jupiter_day",
            ],
        )
        self.assertTrue(by_id["golden_01_zaton_day"]["pass"])
        self.assertFalse(by_id["golden_06_main_menu"]["pass"])
        self.assertEqual(by_id["golden_06_main_menu"]["error"], "missing_cand")
        self.assertFalse(by_id["golden_07_hud_ammo"]["pass"])
        self.assertEqual(by_id["golden_07_hud_ammo"]["error"], "missing_ref")
        self.assertFalse(by_id["golden_08_jupiter_day"]["pass"])
        self.assertEqual(by_id["golden_08_jupiter_day"]["error"], "missing_ref_and_cand")

    def test_unfiltered_zero_pairs_exits_2(self) -> None:
        empty_ref = os.path.join(self.tmp.name, "empty_ref")
        empty_cand = os.path.join(self.tmp.name, "empty_cand")
        os.makedirs(empty_ref)
        os.makedirs(empty_cand)
        code, report = vdf.compare_dirs(empty_ref, empty_cand, self.out_dir)
        self.assertEqual(code, 2)
        self.assertEqual(report, {})

    def test_djpeg_fallback_used_when_other_decoders_missing(self) -> None:
        src_jpg = os.path.join(self.tmp.name, "sample.jpg")
        with open(src_jpg, "wb") as fh:
            fh.write(b"\xff\xd8\xff\xe0fake-jpeg")

        def fake_which(name: str):
            return "/usr/bin/djpeg" if name == "djpeg" else None

        def fake_run(cmd, **_kwargs):
            self.assertEqual(cmd[0], "/usr/bin/djpeg")
            self.assertEqual(cmd[1:3], ["-ppm", "-outfile"])
            _write_ppm(cmd[3], 4, 4, lambda x, y: (x * 40, y * 40, 100))

        with (
            mock.patch.object(vdf.shutil, "which", side_effect=fake_which),
            mock.patch.object(vdf.subprocess, "run", side_effect=fake_run) as run_mock,
        ):
            w, h, rgb = vdf._convert_via_external_tool(src_jpg, self.tmp.name)

        self.assertEqual((w, h, len(rgb)), (4, 4, 48))
        self.assertEqual(run_mock.call_count, 1)


if __name__ == "__main__":
    unittest.main()
