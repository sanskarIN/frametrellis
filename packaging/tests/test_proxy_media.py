# SPDX-License-Identifier: GPL-3.0-or-later

from concurrent.futures import ThreadPoolExecutor
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch


TOOL = Path(__file__).resolve().parents[2] / "tools" / "proxy_media.py"

_SPEC = importlib.util.spec_from_file_location("proxy_media_identity", TOOL)
assert _SPEC is not None and _SPEC.loader is not None
_PROXY = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(_PROXY)


class SourceIdentityTests(unittest.TestCase):
    def test_reopens_unicode_path_instead_of_comparing_path_stat(self):
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / "मीडिया source.mov"
            source.write_bytes(b"unchanged media")
            with patch.object(Path, "stat", side_effect=AssertionError("incompatible path stat")):
                reply = _PROXY.identity(source)
            self.assertEqual(reply, {
                "size": 15, "sha256": hashlib.sha256(b"unchanged media").hexdigest(),
            })

    def test_rejects_path_rebound_to_different_file(self):
        with tempfile.TemporaryDirectory() as temp:
            original = Path(temp) / "original.mov"
            replacement = Path(temp) / "replacement.mov"
            original.write_bytes(b"original")
            replacement.write_bytes(b"replaced")
            source = Mock()
            source.open.side_effect = [original.open("rb"), replacement.open("rb")]
            # Simulate a different inode looked up at the original path after hashing.
            with self.assertRaisesRegex(_PROXY.ProxyError, "media changed while reading"):
                _PROXY.identity(source)
            self.assertEqual(source.open.call_count, 2)


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", *map(str, args)], check=True)


def video_size(path):
    result = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0",
         "-show_entries", "stream=width,height", "-of", "json", str(path)],
        text=True,
    )
    stream = json.loads(result)["streams"][0]
    return stream["width"], stream["height"]


@unittest.skipUnless(shutil.which("ffmpeg") and shutil.which("ffprobe"), "needs FFmpeg tools")
class ProxyMediaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        encoders = subprocess.check_output(["ffmpeg", "-v", "error", "-encoders"], text=True)
        if "libx264" not in encoders:
            raise unittest.SkipTest("needs software libx264 encoder")
        cls.scratch = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.scratch.cleanup)
        cls.source = Path(cls.scratch.name) / "synthetic.mov"
        ffmpeg(
            "-f", "lavfi", "-i", "testsrc2=size=640x480:rate=30000/1001",
            "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
            "-t", "1", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "pcm_s16le",
            cls.source,
        )

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.cache = self.root / "cache"

    def cli(self, *args, ok=True, env=None):
        result = subprocess.run(
            [sys.executable, str(TOOL), "--cache", str(self.cache), *map(str, args)],
            capture_output=True, text=True, check=ok, env=env,
        )
        if not ok:
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertEqual(result.stdout, "")
            return result.stderr
        return json.loads(result.stdout)

    def generate(self, source=None):
        return self.cli("generate", source or self.source, "--preset", "draft")

    def test_real_fractional_rate_proxy_and_content_relink(self):
        report = self.generate()
        self.assertFalse(report["cache_hit"])
        movie = Path(report["preview"])
        self.assertEqual(video_size(movie), (480, 360))
        receipt = json.loads((movie.parent / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(receipt["source_video"]["rate"], "30000/1001")
        self.assertEqual(receipt["source_video"]["frames"], 30)
        self.assertEqual(receipt["source_video"]["frames"], receipt["proxy_video"]["frames"])
        self.assertEqual(receipt["source_video"]["audio"], receipt["proxy_video"]["audio"])
        copied = shutil.copyfile(self.source, self.root / "relinked.mov")
        second = self.generate(copied)
        self.assertTrue(second["cache_hit"])
        self.assertEqual(second["preview"], report["preview"])

    def test_invalidates_when_source_bytes_change_even_with_same_stat_size(self):
        original = self.root / "original.mov"
        shutil.copyfile(self.source, original)
        before = self.generate(original)
        # Change inert MOV metadata bytes without changing size or mtime.
        stamp = original.stat()
        with original.open("r+b") as fh:
            data = fh.read()
            loc = data.rfind(b"Lavf")
            self.assertGreater(loc, 0)
            fh.seek(loc)
            fh.write(b"Test")
        os.utime(original, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        after = self.generate(original)
        self.assertFalse(after["cache_hit"])
        self.assertNotEqual(after["preview"], before["preview"])

    def test_corrupt_cache_is_not_silently_used(self):
        movie = Path(self.generate()["preview"])
        movie.write_bytes(b"damaged")
        error = self.cli("generate", self.source, "--preset", "draft", ok=False)
        self.assertIn("cache entry validation failed", error)

    def test_vfr_fails_closed_without_complete_cache(self):
        source = self.root / "vfr.mov"
        ffmpeg(
            "-f", "lavfi", "-i", "testsrc2=size=640x480:rate=30",
            "-vf", "setpts=PTS+if(gte(N\\,12)\\,0.1/TB\\,0)",
            "-frames:v", "30", "-fps_mode", "passthrough",
            "-c:v", "libx264", "-pix_fmt", "yuv420p", source,
        )
        error = self.cli("generate", source, "--preset", "draft", ok=False)
        self.assertIn("timestamps", error)
        self.assertEqual(list(self.cache.iterdir()), [])

    def test_export_selection_rejects_proxy_and_accepts_exact_original(self):
        report = self.generate()
        sha = report["source"]["sha256"]
        error = self.cli("export-source", report["preview"], "--sha256", sha, ok=False)
        self.assertIn("proxy cache", error)
        impostor = self.root / "impostor.mov"
        shutil.copyfile(report["preview"], impostor)
        error = self.cli("export-source", impostor, "--sha256", sha, ok=False)
        self.assertIn("does not match source identity", error)
        original = self.cli("export-source", self.source, "--sha256", sha)
        output = self.root / "export.mov"
        ffmpeg("-i", original["export_original"], "-c", "copy", output)
        self.assertEqual(video_size(output), (640, 480))

    def test_parallel_generators_publish_one_complete_entry(self):
        with ThreadPoolExecutor(max_workers=2) as pool:
            pending = [pool.submit(self.generate) for _ in range(2)]
            first, second = (job.result() for job in pending)
        self.assertEqual(first["preview"], second["preview"])
        self.assertEqual({first["cache_hit"], second["cache_hit"]}, {False, True})
        self.assertEqual(len(list(self.cache.iterdir())), 1)

    def select(self, source=None, digest=None, preset="draft", **kwargs):
        return self.cli("resolve-preview", source or self.source,
                        "--sha256", digest or hashlib.sha256(self.source.read_bytes()).hexdigest(),
                        "--preset", preset, **kwargs)

    def test_resolve_preview_does_not_create_cache_on_a_miss(self):
        selection = self.select()
        self.assertEqual((selection["kind"], selection["reason"]), ("original", "cache_miss"))
        self.assertEqual(Path(selection["preview"]), self.source)
        self.assertFalse(self.cache.exists())

    def test_resolve_preview_only_uses_the_selected_preset_and_verified_relink(self):
        generated = self.generate()
        relink = self.root / "copy.mov"
        shutil.copyfile(self.source, relink)
        selection = self.select(relink)
        self.assertEqual((selection["kind"], selection["reason"]), ("proxy", None))
        self.assertEqual(selection["preview"], generated["preview"])
        self.assertEqual(video_size(selection["preview"]), (480, 360))
        fallback = self.select(relink, preset="review")
        self.assertEqual((fallback["kind"], fallback["reason"]), ("original", "cache_miss"))
        self.assertEqual(Path(fallback["preview"]), relink)
        self.assertEqual(len(list(self.cache.iterdir())), 1)

    def test_resolve_preview_falls_back_on_damaged_cache_without_repair(self):
        movie = Path(self.generate()["preview"])
        manifest = movie.parent / "manifest.json"
        original_manifest = manifest.read_bytes()
        for damaged in (b"truncated JSON {", b"[]", b"null"):
            with self.subTest(manifest=damaged):
                manifest.write_bytes(damaged)
                result = self.select()
                self.assertEqual((result["kind"], result["reason"]), ("original", "cache_invalid"))
                self.assertEqual(Path(result["preview"]), self.source)
                self.assertEqual(manifest.read_bytes(), damaged)
        manifest.write_bytes(original_manifest)
        movie.write_bytes(b"truncated movie")
        self.assertEqual(self.select()["reason"], "cache_invalid")
        self.assertEqual(movie.read_bytes(), b"truncated movie")

    def test_resolve_preview_can_use_original_without_ffmpeg(self):
        self.generate()
        result = self.select(env=dict(os.environ, PATH=""))
        self.assertEqual((result["kind"], result["reason"]), ("original", "encoder_unavailable"))
        self.assertEqual(Path(result["preview"]), self.source)

    def test_resolve_preview_rejects_missing_changed_or_cached_original(self):
        movie = Path(self.generate()["preview"])
        self.assertIn("proxy cache", self.select(movie, ok=False))
        original = self.root / "relinked.mov"
        original.write_bytes(b"unverified")
        self.assertIn("does not match source identity", self.select(original, ok=False))
        original.unlink()
        self.select(original, ok=False)
        self.assertIn("invalid source identity", self.select(digest="not-a-digest", ok=False))

    def test_encoder_progress_never_pollutes_json_receipt(self):
        result = subprocess.run(
            [sys.executable, str(TOOL), "--cache", str(self.cache), "generate",
             str(self.source), "--preset", "draft", "--progress"],
            capture_output=True, text=True, check=True,
        )
        self.assertIn("progress=end", result.stderr)
        self.assertFalse(json.loads(result.stdout)["cache_hit"])
