# SPDX-License-Identifier: GPL-3.0-or-later
"""Network-free tests for FrameTrellis synthetic extended-export fixture."""
from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from fractions import Fraction
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "make_export_stress_fixture.py"
SPEC = importlib.util.spec_from_file_location("make_export_stress_fixture", SCRIPT)
assert SPEC and SPEC.loader
fixture = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(fixture)


def sample() -> dict:
    def track(name: str, kind: str, with_clip: bool) -> dict:
        return {
            "id": name,
            "kind": kind,
            "clips": [{
                "id": "clip-" + name, "media": "media-" + name,
                "start": 0, "in": 0, "duration": 49, "gain": 1.0,
            }] if with_clip else [],
        }
    return {
        "format": "org.frametrellis.project", "version": 6,
        "project": {
            "name": "FrameTrellis self-test",
            "settings": {"width": 640, "height": 360, "frameRate": "25/1"},
            "tracks": [
                track("v1", "video", True), track("v2", "video", True),
                track("a1", "audio", True), track("a2", "audio", False),
            ],
        },
    }


def captioned_sample() -> dict:
    original = sample()
    # Matches the fields emitted by project_serializer.cpp and self_test.cpp.
    original["project"]["subtitles"] = {
        "burnIn": True, "fontPercent": 6, "background": True,
        "cues": [{
            "id": "self-test-subtitle", "startMs": 100, "endMs": 1500,
            "text": "FrameTrellis subtitles",
        }],
    }
    return original


class ExtendedFixtureTests(unittest.TestCase):
    def test_repeats_three_tracks_without_modifying_original(self):
        original = sample()
        stretched, seconds = fixture.stretch(original, 30)
        self.assertEqual(seconds, Fraction(49 * 30, 25))
        self.assertEqual(original["project"]["tracks"][0]["clips"][0]["start"], 0)
        self.assertEqual(len(original["project"]["tracks"][0]["clips"]), 1)
        tracks = stretched["project"]["tracks"]
        self.assertEqual([len(t["clips"]) for t in tracks], [30, 30, 30, 0])
        self.assertEqual([c["start"] for c in tracks[0]["clips"]], [49 * i for i in range(30)])
        self.assertEqual({c["in"] for c in tracks[0]["clips"]}, {0})
        ids = [c["id"] for t in tracks for c in t["clips"]]
        self.assertEqual(len(ids), len(set(ids)))

    def test_repeats_caption_in_every_exact_clip_period(self):
        original = captioned_sample()
        before = json.dumps(original)
        result, seconds = fixture.stretch(original, 50)
        self.assertEqual(json.dumps(original), before)
        orig = original["project"]["subtitles"]
        stretched = result["project"]["subtitles"]
        cues = stretched["cues"]
        self.assertEqual({k: v for k, v in stretched.items() if k != "cues"},
                         {k: v for k, v in orig.items() if k != "cues"})
        self.assertEqual(cues[0], orig["cues"][0])
        self.assertEqual(len(cues), 50)
        self.assertEqual(len({cue["id"] for cue in cues}), 50)
        self.assertEqual({cue["text"] for cue in cues}, {"FrameTrellis subtitles"})
        boundaries = [
            Fraction(clip["start"] * 1000, 25)
            for clip in result["project"]["tracks"][0]["clips"]
        ]
        self.assertEqual([cue["startMs"] for cue in cues], [t + 100 for t in boundaries])
        self.assertEqual([cue["endMs"] for cue in cues], [t + 1500 for t in boundaries])
        self.assertLess(cues[-1]["endMs"], seconds * 1000)

    def test_caption_ends_at_period_boundary(self):
        original = captioned_sample()
        first = original["project"]["subtitles"]["cues"][0]
        first["startMs"], first["endMs"] = 0, 1960
        result, _ = fixture.stretch(original, 2)
        first, second = result["project"]["subtitles"]["cues"]
        self.assertEqual(first["endMs"], second["startMs"])
        self.assertEqual(second["endMs"], 3920)

    def test_older_fixture_does_not_gain_a_subtitle_track(self):
        result, _ = fixture.stretch(sample(), 2)
        self.assertNotIn("subtitles", result["project"])

    def test_rejects_disabled_or_unexpected_subtitles(self):
        for invalid in (None, {"burnIn": False}, {"burnIn": True, "cues": []}):
            with self.subTest(invalid=invalid):
                original = captioned_sample()
                original["project"]["subtitles"] = invalid
                with self.assertRaisesRegex(ValueError, "generated self-test subtitle"):
                    fixture.stretch(original, 2)
        original = captioned_sample()
        original["project"]["subtitles"]["cues"][0]["text"] = "Unrelated subtitle"
        with self.assertRaisesRegex(ValueError, "subtitle content"):
            fixture.stretch(original, 2)

    def test_rejects_subtitle_times_outside_clip_period_or_wrong_types(self):
        for start, end in ((-1, 500), (100, 1961), (100, 100), (False, 500), (100, 500.5)):
            with self.subTest(start=start, end=end):
                original = captioned_sample()
                cue = original["project"]["subtitles"]["cues"][0]
                cue["startMs"], cue["endMs"] = start, end
                with self.assertRaisesRegex(ValueError, "fit entirely"):
                    fixture.stretch(original, 2)

    def test_cli_keeps_decimal_duration_stdout_and_serializes_final_caption(self):
        with tempfile.TemporaryDirectory() as tmp:
            src, out = Path(tmp) / "source.ftproj", Path(tmp) / "extended.ftproj"
            src.write_text(json.dumps(captioned_sample()), encoding="utf-8")
            completed = subprocess.run(
                [sys.executable, str(SCRIPT), "--input", str(src),
                 "--output", str(out), "--repeats", "30"],
                capture_output=True, text=True, timeout=10, check=True,
            )
            self.assertEqual(completed.stdout, "58.800000\n")
            self.assertEqual(completed.stderr, "")
            final = json.loads(out.read_text(encoding="utf-8"))["project"]["subtitles"]["cues"]
            self.assertEqual(len(final), 30)
            self.assertEqual(final[-1]["startMs"], 56940)
            self.assertEqual(final[-1]["endMs"], 58340)

    def test_rejects_bad_shape_mismatched_duration_and_wrong_project(self):
        bad = sample()
        bad["project"]["name"] = "private project"
        with self.assertRaisesRegex(ValueError, "disposable"):
            fixture.stretch(bad, 30)
        bad = sample()
        bad["project"]["tracks"][2]["clips"][0]["duration"] = 40
        with self.assertRaisesRegex(ValueError, "single duration"):
            fixture.stretch(bad, 30)
        bad = sample()
        bad["project"]["tracks"][0]["clips"][0]["start"] = 20
        with self.assertRaisesRegex(ValueError, "frame zero"):
            fixture.stretch(bad, 30)

    def test_rejects_invalid_repeat_count(self):
        for count in (0, 1, 51, -1):
            with self.assertRaisesRegex(ValueError, "between 2 and 50"):
                fixture.stretch(sample(), count)

    def test_writes_new_project_and_never_overwrites(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "self-test.ftproj"
            out = root / "long.ftproj"
            src.write_text(json.dumps(sample()), encoding="utf-8")
            self.assertEqual(fixture.make_fixture(src, out, 2), Fraction(98, 25))
            contents = out.read_bytes()
            with self.assertRaisesRegex(ValueError, "Refusing to overwrite"):
                fixture.make_fixture(src, out, 2)
            self.assertEqual(out.read_bytes(), contents)
            self.assertEqual(json.loads(src.read_text())["project"]["name"],
                             "FrameTrellis self-test")


if __name__ == "__main__":
    unittest.main()
