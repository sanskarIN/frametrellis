# SPDX-License-Identifier: GPL-3.0-or-later
"""Portable regression tests for the independent video/audio release gate."""
from __future__ import annotations

import importlib.util
import json
import subprocess
import tempfile
import unittest
from fractions import Fraction
from pathlib import Path
from unittest import mock

SCRIPT = Path(__file__).resolve().parents[1] / "verify_export_media.py"
SPEC = importlib.util.spec_from_file_location("verify_export_media", SCRIPT)
assert SPEC and SPEC.loader
checker = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(checker)


def synthetic_probe() -> dict:
    return {
        "streams": [
            {
                "codec_type": "video",
                "codec_name": "h264",
                "width": 640,
                "height": 360,
                "avg_frame_rate": "25/1",
                "r_frame_rate": "25/1",
                "duration": "2.0",
                "nb_read_frames": "50",
            },
            {
                "codec_type": "audio",
                "codec_name": "aac",
                "sample_rate": "48000",
                "channels": 2,
                "duration": "2.04",
            },
        ],
        "format": {
            "format_name": "mov,mp4,m4a,3gp,3g2,mj2",
            "duration": "2.04",
        },
    }


class IndependentExportVerifierTests(unittest.TestCase):
    def inspect(self, info: object, fps: Fraction = Fraction(25, 1)) -> list[str]:
        return checker.probe_problems(info, fps, 640, 360, 2.0)

    def test_accepts_valid_h264_aac_mp4(self):
        self.assertEqual(self.inspect(synthetic_probe()), [])

    def test_accepts_mpeg4_fallback_and_rational_fps(self):
        info = synthetic_probe()
        info["streams"][0]["codec_name"] = "mpeg4"
        info["streams"][0]["avg_frame_rate"] = "30000/1001"
        self.assertEqual(self.inspect(info, Fraction(30000, 1001)), [])

    def test_falls_back_to_r_frame_rate_when_avg_unknown(self):
        info = synthetic_probe()
        info["streams"][0]["avg_frame_rate"] = "0/0"
        self.assertEqual(self.inspect(info), [])

    def test_invalid_frame_rate_does_not_crash(self):
        for rate in ("0/0", "-1/2", "nonsense", None, ""):
            self.assertIsNone(checker.parse_rate(rate))

    def test_missing_audio_rejected(self):
        info = synthetic_probe()
        info["streams"].pop()
        self.assertTrue(any("exactly one audio stream" in p for p in self.inspect(info)))

    def test_multiple_video_streams_rejected(self):
        info = synthetic_probe()
        info["streams"].append(dict(info["streams"][0]))
        self.assertTrue(any("exactly one video stream" in p for p in self.inspect(info)))

    def test_wrong_frame_rate_rejected(self):
        info = synthetic_probe()
        info["streams"][0]["avg_frame_rate"] = "24/1"
        self.assertTrue(any("frame rate" in p for p in self.inspect(info)))

    def test_wrong_size_rejected(self):
        info = synthetic_probe()
        info["streams"][0]["width"] = 1280
        self.assertTrue(any("dimensions" in p for p in self.inspect(info)))

    def test_non_aac_rejected(self):
        info = synthetic_probe()
        info["streams"][1]["codec_name"] = "mp3"
        self.assertTrue(any("expected AAC" in p for p in self.inspect(info)))

    def test_non_mp4_rejected(self):
        info = synthetic_probe()
        info["format"]["format_name"] = "matroska,webm"
        self.assertTrue(any("not an MP4" in p for p in self.inspect(info)))

    def test_missing_invalid_duration_rejected(self):
        for duration in ("nan", "inf", "-2", "2.5", None):
            info = synthetic_probe()
            info["format"]["duration"] = duration
            self.assertTrue(
                any("container duration" in p for p in self.inspect(info)),
                f"invalid duration={duration}",
            )

    def test_invalid_audio_channels_rejected(self):
        info = synthetic_probe()
        info["streams"][1]["channels"] = 0
        self.assertTrue(any("audio layout" in p for p in self.inspect(info)))

    def test_long_output_missing_multiple_seconds_is_rejected(self):
        info = synthetic_probe()
        info["format"]["duration"] = "55.0"
        self.assertTrue(any("container duration" in message for message in
                            checker.probe_problems(info, Fraction(25), 640, 360, 60.0)))
        info["format"]["duration"] = "59.5"
        for stream in info["streams"]:
            stream["duration"] = "60.0"
        self.assertEqual(checker.probe_problems(info, Fraction(25), 640, 360, 60.0), [])

    def test_thirty_minute_render_cannot_hide_missing_seconds(self):
        info = synthetic_probe()
        for stream in info["streams"]:
            stream["duration"] = "1800.0"
        # A plain 2% window would allow a 36-second truncation at 30 minutes.
        for short_duration in ("1797.0", "1803.0"):
            info["format"]["duration"] = short_duration
            problems = checker.probe_problems(info, Fraction(25), 640, 360, 1800.0)
            self.assertTrue(any("container duration" in p for p in problems))
        for close_duration in ("1799.0", "1801.0"):
            info["format"]["duration"] = close_duration
            self.assertEqual(
                checker.probe_problems(info, Fraction(25), 640, 360, 1800.0), []
            )

    def test_complete_container_cannot_hide_truncated_stream(self):
        for index, name in ((0, "video"), (1, "audio")):
            for stream_duration in ("1797.0", "1803.0", "nan", "inf", "N/A", "0", None):
                with self.subTest(stream=name, duration=stream_duration):
                    info = synthetic_probe()
                    info["format"]["duration"] = "1800.0"
                    for stream in info["streams"]:
                        stream["duration"] = "1800.0"
                    info["streams"][index]["duration"] = stream_duration
                    problems = checker.probe_problems(
                        info, Fraction(25), 640, 360, 1800.0
                    )
                    self.assertTrue(
                        any(f"{name} stream duration" in p for p in problems),
                        problems,
                    )

    def test_stream_duration_allows_normal_encoder_rounding(self):
        info = synthetic_probe()
        info["streams"][0]["duration"] = "1.96"
        info["streams"][1]["duration"] = "2.08"
        self.assertEqual(self.inspect(info), [])

    def test_missing_stream_duration_fails_closed(self):
        info = synthetic_probe()
        del info["streams"][1]["duration"]
        self.assertTrue(any("audio stream duration" in p for p in self.inspect(info)))

    def test_missing_json_metadata_rejected(self):
        self.assertTrue(self.inspect(None))
        self.assertTrue(self.inspect({}))

    def test_volume_detect_accepts_signal_and_rejects_silence(self):
        self.assertEqual(
            checker.mean_volume_dbfs("[Parsed_volumedetect_0] mean_volume: -20.5 dB"),
            -20.5,
        )
        self.assertEqual(
            checker.mean_volume_dbfs("[Parsed_volumedetect_0] mean_volume: -inf dB"),
            float("-inf"),
        )
        self.assertIsNone(checker.mean_volume_dbfs("no volume"))

    def test_probe_decoded_count_must_be_unambiguous(self):
        self.assertEqual(checker.decoded_video_frame_count(synthetic_probe()), 50)
        for value in ("", "N/A", None, "-1", "0", "5.5", "50x", 50, "9" * 200):
            with self.subTest(value=value):
                info = synthetic_probe()
                info["streams"][0]["nb_read_frames"] = value
                self.assertIsNone(checker.decoded_video_frame_count(info))
        self.assertIsNone(checker.decoded_video_frame_count({"streams": []}))

    def test_video_frame_count_catches_missing_picture_despite_valid_durations(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "short-picture.mp4"
            media.write_bytes(b"x" * 2048)
            info = synthetic_probe()
            info["streams"][0]["nb_read_frames"] = "10"
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(info), stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -18.0 dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports) as run:
                problems = checker.verify(media, Fraction(25), 640, 360, 2.0, -60)
                self.assertTrue(any("decoded video frame count 10" in p for p in problems))
                self.assertEqual(run.call_count, 3)

    def test_single_frame_requires_exact_decoded_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "single-frame.mp4"
            media.write_bytes(b"x" * 2048)
            for frames in (1, 2):
                with self.subTest(frames=frames):
                    info = synthetic_probe()
                    info["format"]["duration"] = "0.08"
                    for stream in info["streams"]:
                        stream["duration"] = "0.08"
                    info["streams"][0]["nb_read_frames"] = str(frames)
                    reports = [
                        subprocess.CompletedProcess([], 0, stdout=json.dumps(info), stderr=""),
                        subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                        subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -18 dB"),
                    ]
                    with mock.patch.object(checker, "run_command", side_effect=reports):
                        problems = checker.verify(
                            media, Fraction(25), 640, 360, 0.04, -60, expected_frames=1,
                        )
                    if frames == 1:
                        self.assertEqual(problems, [])
                    else:
                        self.assertTrue(
                            any("decoded video frame count 2" in p for p in problems), problems,
                        )

    def test_exact_count_overrides_duration_tolerance(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "range.mp4"
            media.write_bytes(b"x" * 2048)
            info = synthetic_probe()
            for stream in info["streams"]:
                stream["duration"] = "2.04"
            info["streams"][0]["nb_read_frames"] = "51"
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(info), stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -18 dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports):
                problems = checker.verify(
                    media, Fraction(25), 640, 360, 2.02, -60, expected_frames=50,
                )
            self.assertTrue(
                any("decoded video frame count 51; expected 50 frames" in p for p in problems),
                problems,
            )

    def test_missing_decoded_frame_count_fails_closed(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "uncounted.mp4"
            media.write_bytes(b"x" * 2048)
            info = synthetic_probe()
            del info["streams"][0]["nb_read_frames"]
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(info), stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -18.0 dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports):
                problems = checker.verify(media, Fraction(25), 640, 360, 2.0, -60)
                self.assertTrue(any("valid decoded video frame count" in p for p in problems))

    def test_fractional_fps_allows_normal_frame_boundary_rounding(self):
        info = synthetic_probe()
        info["streams"][0]["avg_frame_rate"] = "30000/1001"
        info["streams"][0]["r_frame_rate"] = "30000/1001"
        info["streams"][0]["nb_read_frames"] = "59"
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "fractional.mp4"
            media.write_bytes(b"x" * 2048)
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(info), stderr=""),
                subprocess.CompletedProcess(
                    [], 0, stdout="", stderr=""
                ),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -22.0 dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports):
                self.assertEqual(
                    checker.verify(media, Fraction(30000, 1001), 640, 360, 2.0, -60),
                    [],
                )

    def test_missing_media_is_rejected_without_executing_tools(self):
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(checker, "run_command") as run,
        ):
            self.assertTrue(
                checker.verify(Path(tmp) / "missing.mp4", Fraction(25), 640, 360, 2.0, -60)
            )
            run.assert_not_called()

    def test_independent_bitstream_checks_execute_and_accept_real_signal(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "sample.mp4"
            media.write_bytes(b"x" * 2048)
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(synthetic_probe()), stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -22.0 dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports) as run:
                self.assertEqual(checker.verify(media, Fraction(25), 640, 360, 2.0, -60), [])
                self.assertEqual(run.call_count, 3)
                self.assertEqual(run.call_args_list[1].args[0][0], "ffmpeg")
                self.assertIn("-xerror", run.call_args_list[1].args[0])
                self.assertNotIn("-vsync", run.call_args_list[1].args[0])
                self.assertNotIn("-progress", run.call_args_list[1].args[0])
                self.assertIn("-count_frames", run.call_args_list[0].args[0])
                self.assertIn("-xerror", run.call_args_list[2].args[0])
                probe_args = run.call_args_list[0].args[0]
                entries = probe_args[probe_args.index("-show_entries") + 1]
                self.assertIn("sample_rate,channels,duration,nb_read_frames:format=", entries)
                self.assertEqual(run.call_args_list[0].kwargs["timeout"], 60)
                self.assertEqual(run.call_args_list[1].kwargs["timeout"], 60)
                self.assertEqual(run.call_args_list[2].kwargs["timeout"], 60)

    def test_long_decode_timeout_is_passed_to_both_ffmpeg_streams(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "long-review.mp4"
            media.write_bytes(b"x" * 2048)
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(synthetic_probe()), stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -22.0 dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports) as run:
                self.assertEqual(
                    checker.verify(media, Fraction(25), 640, 360, 2.0, -60, 7200), []
                )
                self.assertEqual(run.call_count, 3)
                # Frame-count probing now decodes all video, so it must receive
                # the same long physical-QA deadline as each FFmpeg decode.
                self.assertEqual(run.call_args_list[0].kwargs["timeout"], 7200)
                self.assertEqual(run.call_args_list[1].kwargs["timeout"], 7200)
                self.assertEqual(run.call_args_list[2].kwargs["timeout"], 7200)

    def test_cli_decode_timeout_default_and_bounds(self):
        with mock.patch.object(checker, "verify", return_value=[]) as verify:
            with mock.patch("sys.argv", ["verify_export_media.py", "synthetic.mp4"]):
                self.assertEqual(checker.main(), 0)
                self.assertEqual(verify.call_args.args[-1], 60)
            for seconds in (10, 1800, 7200):
                with mock.patch("sys.argv", [
                    "verify_export_media.py", "synthetic.mp4",
                    "--decode-timeout-seconds", str(seconds),
                ]):
                    self.assertEqual(checker.main(), 0)
                    self.assertEqual(verify.call_args.args[-1], seconds)
            for seconds in (0, 9, 7201):
                with mock.patch("sys.argv", [
                    "verify_export_media.py", "synthetic.mp4",
                    "--decode-timeout-seconds", str(seconds),
                ]), self.assertRaises(SystemExit) as exited:
                    checker.main()
                self.assertEqual(exited.exception.code, 2)

    def test_silent_audio_rejected_even_when_probe_has_aac(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "sample.mp4"
            media.write_bytes(b"x" * 2048)
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(synthetic_probe()), stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -inf dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports):
                self.assertTrue(
                    any("silent or too quiet" in p for p in checker.verify(
                        media, Fraction(25), 640, 360, 2.0, -60
                    ))
                )

    def test_corrupt_video_decode_fails_despite_valid_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "sample.mp4"
            media.write_bytes(b"x" * 2048)
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(synthetic_probe()), stderr=""),
                subprocess.CompletedProcess([], 1, stdout="", stderr="Invalid NAL unit"),
                subprocess.CompletedProcess([], 0, stdout="", stderr="mean_volume: -18.0 dB"),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports):
                self.assertTrue(any("decode video" in p for p in checker.verify(
                    media, Fraction(25), 640, 360, 2.0, -60
                )))


    def test_corrupt_audio_fails_even_with_non_silent_volume(self):
        with tempfile.TemporaryDirectory() as tmp:
            media = Path(tmp) / "sample.mp4"
            media.write_bytes(b"x" * 2048)
            reports = [
                subprocess.CompletedProcess([], 0, stdout=json.dumps(synthetic_probe()), stderr=""),
                subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                subprocess.CompletedProcess(
                    [], 1, stdout="", stderr="AAC decode error\nmean_volume: -18.0 dB"
                ),
            ]
            with mock.patch.object(checker, "run_command", side_effect=reports):
                self.assertTrue(any("decode audio" in p for p in checker.verify(
                    media, Fraction(25), 640, 360, 2.0, -60
                )))


if __name__ == "__main__":
    unittest.main()
