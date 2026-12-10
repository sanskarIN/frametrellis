# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent BT.709 code-level and opt-in export verification tests."""
from __future__ import annotations

import importlib.util
import shutil
import subprocess
import sys
import tempfile
import unittest
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "verify_export_media.py"
SPEC = importlib.util.spec_from_file_location("verify_export_media", SCRIPT)
assert SPEC and SPEC.loader
checker = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(checker)

WIDTH, HEIGHT = 96, 64
RGB = ((0, 0, 0), (1, 1, 1), (1, 0, 0), (0, 1, 0), (0, 0, 1), (".5", ".5", ".5"))


def bt709_oracle(rgb: tuple) -> tuple[int, ...]:
    red, green, blue = map(Decimal, rgb)
    kr, kb = Decimal(".2126"), Decimal(".0722")
    luminance = kr * red + (1 - kr - kb) * green + kb * blue
    # Derive the separate chroma scales directly from Kr and Kb.
    values = (16 + 219 * luminance,
              128 + 112 * (blue - luminance) / (1 - kb),
              128 + 112 * (red - luminance) / (1 - kr))
    return tuple(int(value.to_integral_value(rounding=ROUND_HALF_UP)) for value in values)


def chart_frame(width: int, height: int, *, expanded=False) -> bytes:
    values = [bt709_oracle(rgb) for rgb in RGB]
    if expanded:
        # Model interpreting legal-range source code values as already
        # expanded samples while leaving the eventual BT.709 limited tags.
        values = [(round((y - 16) * 255 / 219), u, v) for y, u, v in values]
    output = []
    for channel, scale in ((0, 1), (1, 2), (2, 2)):
        cell, rows = width // (scale * 3), height // (scale * 2)
        for row in range(2):
            line = bytes(code[channel] for code in values[3 * row:3 * row + 3])
            repeat = b"".join(bytes([byte]) * cell for byte in line)
            output.append(repeat * rows)
    return b"".join(output)


class ExportColorTests(unittest.TestCase):
    def test_chart_matches_independent_bt709_derivation(self):
        self.assertEqual([codes for _, codes in checker.CHART_CODES], list(map(bt709_oracle, RGB)))
        self.assertEqual(checker.chart_problems(chart_frame(WIDTH, HEIGHT), WIDTH, HEIGHT), [])

    def test_wrong_black_white_codes_fail(self):
        self.assertTrue(any("black Y" in problem for problem in
                            checker.chart_problems(chart_frame(WIDTH, HEIGHT, expanded=True),
                                                   WIDTH, HEIGHT)))

    def test_plane_and_linear_order_errors_are_detected(self):
        frame = chart_frame(WIDTH, HEIGHT)
        pixels = WIDTH * HEIGHT
        exchanged = frame[:pixels] + frame[pixels * 5 // 4:] + frame[pixels:pixels * 5 // 4]
        problems = checker.chart_problems(exchanged, WIDTH, HEIGHT)
        self.assertTrue(any("red Cr" in problem for problem in problems))

    def test_malformed_frame_cannot_pass(self):
        for width, height in [(WIDTH, HEIGHT), (95, 64), (16_384, 16_384)]:
            self.assertTrue(checker.chart_problems(b"", width, height))

    def test_required_metadata_is_exact_and_complete(self):
        for profile, codes in checker.COLOR_PROFILES.items():
            with self.subTest(profile=profile):
                tags = dict(zip(checker.COLOR_FIELDS, codes, strict=True))
                self.assertEqual(checker.color_metadata_problems(tags, profile), [])
                for field in tags:
                    wrong = tags.copy()
                    wrong[field] = "unknown"
                    self.assertEqual(len(checker.color_metadata_problems(wrong, profile)), 1)
                self.assertEqual(len(checker.color_metadata_problems({}, profile)), 4)

    @unittest.skipUnless(
        shutil.which("ffmpeg") and shutil.which("ffprobe"), "requires FFmpeg tools"
    )
    def test_real_h264_cli_distinguishes_tags_pixels_and_legacy_behavior(self):
        encoders = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True,
                                  text=True, check=True, timeout=10).stdout
        if " libx264 " not in encoders or " aac " not in encoders:
            self.skipTest("requires H.264 libx264 and AAC encoders")
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name, expanded, primaries in (("good", False, "bt709"),
                                               ("wrong-levels", True, "bt709"),
                                               ("wrong-primaries", False, "smpte170m")):
                with self.subTest(fixture=name):
                    source, output = root / "chart.yuv", root / f"{name}.mp4"
                    source.write_bytes(chart_frame(WIDTH, HEIGHT, expanded=expanded) * 2)
                    subprocess.run([
                        "ffmpeg", "-hide_banner", "-v", "error", "-nostdin", "-y",
                        "-f", "rawvideo", "-pixel_format", "yuv420p", "-video_size",
                        f"{WIDTH}x{HEIGHT}", "-framerate", "1", "-color_range", "tv",
                        "-colorspace", "bt709", "-i", str(source),
                        "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=2",
                        "-c:v", "libx264", "-threads", "1", "-qp", "0", "-pix_fmt", "+yuv420p",
                        "-colorspace", "bt709", "-color_trc", "bt709",
                        "-color_primaries", primaries, "-color_range", "tv",
                        "-x264-params", f"colorprim={primaries}:transfer=bt709:colormatrix=bt709",
                        "-movflags", "+write_colr",
                        "-c:a", "aac", "-t", "2", str(output),
                    ], capture_output=True, text=True, check=True, timeout=20)
                    command = [sys.executable, str(SCRIPT), str(output), "--fps", "1",
                               "--width", str(WIDTH), "--height", str(HEIGHT)]
                    legacy = subprocess.run(command, capture_output=True, text=True, timeout=20)
                    self.assertEqual(legacy.returncode, 0, legacy.stderr)
                    gated = subprocess.run(command + ["--color-profile", "bt709-limited",
                                                      "--bt709-chart"],
                                           capture_output=True, text=True, timeout=20)
                    self.assertEqual(gated.returncode, int(name != "good"), gated.stderr)
                    if name == "wrong-levels":
                        self.assertIn("calibration black Y", gated.stderr)
                    if name == "wrong-primaries":
                        self.assertIn("color_primaries", gated.stderr)
