# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
"""Network-free positive and negative checks for manual-release asset validation."""

from __future__ import annotations

import hashlib
import importlib.util
import io
import json
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / "verify_release_assets.py"
spec = importlib.util.spec_from_file_location("verify_release_assets", SOURCE)
assert spec and spec.loader
verifier = importlib.util.module_from_spec(spec)
spec.loader.exec_module(verifier)


class ReleaseAssetVerificationTests(unittest.TestCase):
    VERSION = "1.4.0"

    def setUp(self):
        self.work = tempfile.TemporaryDirectory()
        self.addCleanup(self.work.cleanup)
        self.root = Path(self.work.name)
        prefix = f"FrameTrellis-{self.VERSION}-windows-x64"
        self.installer = self.root / f"{prefix}-setup.exe"
        self.portable = self.root / f"{prefix}.zip"
        self.spdx = self.root / f"{prefix}.spdx.json"
        self.sources = self.root / f"{prefix}-third-party-sources.tar"
        self.installer.write_bytes(b"synthetic test installer")
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"synthetic test executable")
            archive.writestr("FrameTrellis/frametrellis-render.exe", b"synthetic test helper")
        self.spdx.write_text(
            json.dumps(
                {
                    "spdxVersion": "SPDX-2.3",
                    "packages": [{"name": "FrameTrellis", "versionInfo": self.VERSION}],
                }
            ),
            encoding="utf-8",
        )
        self.write_source_archive()

    def write_source_archive(self, *, listed=None, packaged=None, version=None):
        package = "mingw-w64-test-1.0-1.src.tar.zst"
        listed = [package] if listed is None else listed
        packaged = [package] if packaged is None else packaged
        version = self.VERSION if version is None else version
        root = f"FrameTrellis-{self.VERSION}-windows-x64"
        contents = [(f"{root}-sources.json", json.dumps({
            "version": version,
            "base_url": "https://repo.msys2.org/mingw/sources/",
            "archives": listed,
        }).encode("utf-8"))]
        contents.extend((name, b"synthetic source package") for name in packaged)
        with tarfile.open(self.sources, "w") as archive:
            top = tarfile.TarInfo(f"{root}-third-party-sources")
            top.type = tarfile.DIRTYPE
            archive.addfile(top)
            for name, data in contents:
                info = tarfile.TarInfo(f"{top.name}/{name}")
                info.size = len(data)
                archive.addfile(info, io.BytesIO(data))
        self.refresh_manifest()

    def test_source_archive_must_match_inventory(self):
        first = "mingw-w64-first-1.0-1.src.tar.zst"
        second = "mingw-w64-second-2.0-1.src.tar.zst"
        cases = (
            ([first, second], [first], self.VERSION, "missing="),
            ([first], [first, second], self.VERSION, "extra="),
            ([first, first], [first], self.VERSION, "Duplicate source inventory"),
            ([first], [first], "9.9.9", "inventory version"),
        )
        for listed, packaged, version, error in cases:
            with self.subTest(listed=listed, packaged=packaged, version=version):
                self.write_source_archive(listed=listed, packaged=packaged, version=version)
                with self.assertRaisesRegex(ValueError, error):
                    verifier.verify(self.root, self.VERSION)
        self.write_source_archive(listed=[first, second], packaged=[second, first])
        self.assertEqual(len(verifier.verify(self.root, self.VERSION)), 4)

    def refresh_manifest(self):
        self.manifest = self.root / "SHA256SUMS.txt"
        files = (self.installer, self.portable, self.spdx, self.sources)
        self.manifest.write_text(
            "".join(
                f"{hashlib.sha256(file.read_bytes()).hexdigest()}  {file.name}\n"
                for file in sorted(files)
            ),
            encoding="utf-8",
        )

    def test_valid_release_with_optional_notes(self):
        (self.root / "release-notes.md").write_text("Release notes", encoding="utf-8")
        self.assertEqual(len(verifier.verify(self.root, self.VERSION)), 4)

    def test_rejects_modified_payload(self):
        self.installer.write_bytes(b"tampered file")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_duplicate_manifest_entries(self):
        line = self.manifest.read_text(encoding="utf-8").splitlines()[0] + "\n"
        self.manifest.write_text(line * 4, encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "duplicate"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_missing_payload(self):
        self.sources.unlink()
        with self.assertRaisesRegex(ValueError, "missing="):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_unexpected_release_asset(self):
        (self.root / "extra.exe").write_bytes(b"extra")
        with self.assertRaisesRegex(ValueError, "unexpected="):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_malformed_version(self):
        with self.assertRaisesRegex(ValueError, "Invalid numeric"):
            verifier.verify(self.root, "../1.4.0")

    def test_rejects_missing_portable_executable(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("README.txt", b"no executable")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "frametrellis.exe"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_missing_render_helper(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"gui only")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "frametrellis-render.exe"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_render_helper_outside_gui_directory(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
            archive.writestr("Other/frametrellis-render.exe", b"helper")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "share a directory"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_case_insensitive_zip_name_collision(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
            archive.writestr("FrameTrellis/frametrellis-render.exe", b"helper")
            archive.writestr("frametrellis/FrameTrellis.exe", b"overwrites gui on Windows")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "case-insensitive duplicate"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_unsafe_portable_member(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("../frametrellis.exe", b"unsafe")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "Unsafe portable ZIP"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_windows_incompatible_zip_paths(self):
        for name in ("FrameTrellis/CON.txt", "FrameTrellis/name.",
                     "FrameTrellis/name ", "FrameTrellis/./alias",
                     "FrameTrellis/invalid:name", "C:/outside.txt"):
            with self.subTest(name=name):
                with zipfile.ZipFile(self.portable, "w") as archive:
                    archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
                    archive.writestr("FrameTrellis/frametrellis-render.exe", b"helper")
                    archive.writestr(name, b"unexpected")
                self.refresh_manifest()
                with self.assertRaisesRegex(ValueError, "Unsafe portable ZIP"):
                    verifier.verify(self.root, self.VERSION)

    def test_rejects_file_directory_conflict(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
            archive.writestr("FrameTrellis/frametrellis-render.exe", b"helper")
            archive.writestr("FrameTrellis/plugins", b"file")
            archive.writestr("FrameTrellis/PLUGINS/module.dll", b"module")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "file/directory conflict"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_empty_render_helper(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
            archive.writestr("FrameTrellis/frametrellis-render.exe", b"")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "empty executable"):
            verifier.verify(self.root, self.VERSION)

    def test_accepts_normal_windows_directory_and_plugin(self):
        with zipfile.ZipFile(self.portable, "a") as archive:
            archive.writestr("FrameTrellis/plugins/", b"")
            archive.writestr("FrameTrellis/plugins/Audio filter.dll", b"plugin")
        self.refresh_manifest()
        self.assertEqual(len(verifier.verify(self.root, self.VERSION)), 4)

    def test_rejects_non_file_manifest(self):
        self.manifest.unlink()
        self.manifest.mkdir()
        with self.assertRaisesRegex(ValueError, "regular file"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_win32_unsafe_portable_names(self):
        unsafe = (
            "C:/outside.dll",
            "FrameTrellis/CON",
            "FrameTrellis/AUX.txt",
            "FrameTrellis/COM1.dll",
            "FrameTrellis/LPT1.txt",
            "FrameTrellis/clip.txt.",
            "FrameTrellis/clip.txt ",
            "FrameTrellis/a:b.dll",
            "FrameTrellis/foo?.dll",
            "FrameTrellis/./plugin.dll",
            "FrameTrellis/example\x01.dll",
            "FrameTrellis/folder//plugin.dll",
        )
        for name in unsafe:
            with self.subTest(path=name):
                with zipfile.ZipFile(self.portable, "w") as archive:
                    archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
                    archive.writestr("FrameTrellis/frametrellis-render.exe", b"helper")
                    archive.writestr(name, b"unsafe")
                self.refresh_manifest()
                with self.assertRaisesRegex(ValueError, "Unsafe portable ZIP"):
                    verifier.verify(self.root, self.VERSION)

    def test_rejects_unicode_normalization_collision_in_portable(self):
        with zipfile.ZipFile(self.portable, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
            archive.writestr("FrameTrellis/frametrellis-render.exe", b"helper")
            archive.writestr("FrameTrellis/café.txt", b"composed")
            archive.writestr("FrameTrellis/cafe\u0301.txt", b"decomposed")
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "Unicode-colliding"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_normalization_collisions_in_sources_tar(self):
        with tarfile.open(self.sources, "w") as archive:
            for name in (
                "pkg/FrameTrellis-1.4.0-windows-x64-sources.json",
                "pkg/codec.src.tar.zst",
                "pkg/CODEC.src.tar.zst",
            ):
                data = b"test"
                info = tarfile.TarInfo(name)
                info.size = len(data)
                archive.addfile(info, io.BytesIO(data))
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "Duplicate corresponding-source"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_unsafe_drive_prefix_in_sources_tar(self):
        with tarfile.open(self.sources, "w") as archive:
            info = tarfile.TarInfo("C:/outside.src.tar.zst")
            info.size = 4
            archive.addfile(info, io.BytesIO(b"test"))
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "Unsafe corresponding-source"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_wrong_spdx_version(self):
        self.spdx.write_text(
            json.dumps(
                {
                    "spdxVersion": "SPDX-2.3",
                    "packages": [{"name": "FrameTrellis", "versionInfo": "1.3.1"}],
                }
            ),
            encoding="utf-8",
        )
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "does not describe"):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_tar_without_source_packages(self):
        self.write_source_archive(packaged=[])
        with self.assertRaisesRegex(ValueError, "missing="):
            verifier.verify(self.root, self.VERSION)

    def test_rejects_tar_path_traversal(self):
        with tarfile.open(self.sources, "w") as archive:
            for name in ("pkg/sources.json", "../evil.src.tar.zst"):
                info = tarfile.TarInfo(name)
                info.size = 0
                archive.addfile(info, io.BytesIO())
        self.refresh_manifest()
        with self.assertRaisesRegex(ValueError, "Unsafe corresponding-source"):
            verifier.verify(self.root, self.VERSION)


if __name__ == "__main__":
    unittest.main()
