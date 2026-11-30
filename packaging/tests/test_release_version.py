# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
"""Regression checks for stable and prerelease Windows asset naming."""

import importlib.util
import re
import subprocess
import sys
import unittest
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / "release_version.py"
spec = importlib.util.spec_from_file_location("release_version", SOURCE)
assert spec and spec.loader
# Avoid requiring third-party dependencies: import directly from the packaging folder.
sys.path.insert(0, str(SOURCE.parent))
from release_version import (  # noqa: E402
    require_windows_only_assets,
    require_v15_source_build_assets,
    require_v151_source_build_assets,
    require_v152_source_build_assets,
    require_v153_source_build_assets,
    require_v154_source_build_assets,
    require_v160_source_build_assets,
    resolve_release_version,
)


class ReleaseVersionTests(unittest.TestCase):
    def test_current_project_has_matching_release_notes(self):
        """Catch missing or mismatched notes before building release binaries."""
        root = SOURCE.parents[1]
        cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
        match = re.search(
            r"project\(FrameTrellis\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)",
            cmake,
        )
        self.assertIsNotNone(match, "CMake must declare a numeric project version")
        version = match.group(1)
        notes = root / "docs" / "releases" / f"v{version}.md"
        self.assertTrue(notes.is_file(), f"Missing release notes: {notes}")
        preamble = notes.read_text(encoding="utf-8").splitlines()[:20]
        self.assertTrue(preamble[0].startswith(f"# FrameTrellis {version}"))
        self.assertFalse(
            any(
                re.search(
                    r"^<!--\s*draft|^# .*\b(draft|not released)\b|^>.*not published",
                    line,
                    re.I,
                )
                for line in preamble
            ),
            "Release notes preamble must not advertise a draft or unpublished version",
        )

    def test_stable_release(self):
        result = resolve_release_version("v1.4.0", "1.4.0")
        self.assertEqual(result.version, "1.4.0")
        self.assertEqual(result.package_version, "1.4.0")
        self.assertFalse(result.prerelease)

    def test_prerelease_separates_tag_and_artifact_version(self):
        for tag in ("v1.4.0-alpha.1", "v1.4.0-beta.2", "v1.4.0-rc.1"):
            with self.subTest(tag=tag):
                result = resolve_release_version(tag, "1.4.0")
                self.assertEqual(result.tag, tag)
                self.assertEqual(result.version, tag[1:])
                self.assertEqual(result.package_version, "1.4.0")
                self.assertTrue(result.prerelease)

    def test_legacy_windows_only_release_contract_is_version_gated(self):
        # The old five-file uploader is valid for old Windows-only stable
        # releases, but not for a proposed three-platform featured release.
        require_windows_only_assets(resolve_release_version("v1.4.0", "1.4.0"))
        require_windows_only_assets(resolve_release_version("v1.5.0-beta.1", "1.5.0"))
        for tag, version in (
            ("v1.5.0", "1.5.0"),
            ("v1.5.1", "1.5.1"),
            ("v2.0.0", "2.0.0"),
        ):
            with self.subTest(tag=tag), self.assertRaisesRegex(
                ValueError, "full three-platform release matrix"
            ):
                require_windows_only_assets(resolve_release_version(tag, version))

    def test_explicit_source_build_option_is_exactly_stable_v15(self):
        require_v15_source_build_assets(
            resolve_release_version("v1.5.0", "1.5.0")
        )
        for tag, version in (
            ("v1.4.0", "1.4.0"),
            ("v1.5.0-rc.1", "1.5.0"),
            ("v1.5.1", "1.5.1"),
            ("v2.0.0", "2.0.0"),
        ):
            with self.subTest(tag=tag), self.assertRaisesRegex(
                ValueError, "only for stable v1.5.0"
            ):
                require_v15_source_build_assets(
                    resolve_release_version(tag, version)
                )

    def test_v151_has_separate_exact_scope(self):
        require_v151_source_build_assets(resolve_release_version("v1.5.1", "1.5.1"))
        for tag, version in (
            ("v1.5.0", "1.5.0"),
            ("v1.5.1-rc.1", "1.5.1"),
            ("v1.5.2", "1.5.2"),
            ("v2.0.0", "2.0.0"),
        ):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                require_v151_source_build_assets(resolve_release_version(tag, version))
        process = subprocess.run(
            [
                sys.executable, str(SOURCE), "--tag", "v1.5.1",
                "--project-version", "1.5.1", "--v151-source-build-assets",
            ], capture_output=True, text=True, check=True,
        )
        self.assertIn("package_version=1.5.1", process.stdout)
        for invalid in ("v1.5.0", "v1.5.1-rc.1", "v1.5.2"):
            rejected = subprocess.run(
                [sys.executable, str(SOURCE), "--tag", invalid,
                 "--project-version", invalid[1:].split("-")[0],
                 "--v151-source-build-assets"],
                capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(rejected.returncode, 0)
        conflicting = subprocess.run(
            [sys.executable, str(SOURCE), "--tag", "v1.5.1",
             "--project-version", "1.5.1",
             "--v15-source-build-assets", "--v151-source-build-assets"],
            capture_output=True, text=True, check=False,
        )
        self.assertNotEqual(conflicting.returncode, 0)

    def test_v152_requires_separate_exact_scope_and_no_prerelease(self):
        exact = resolve_release_version("v1.5.2", "1.5.2")
        require_v152_source_build_assets(exact)
        for tag, version in (
            ("v1.5.0", "1.5.0"),
            ("v1.5.1", "1.5.1"),
            ("v1.5.2-rc.1", "1.5.2"),
            ("v1.5.3", "1.5.3"),
            ("v2.0.0", "2.0.0"),
        ):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                require_v152_source_build_assets(
                    resolve_release_version(tag, version)
                )
        passed = subprocess.run(
            [
                sys.executable, str(SOURCE), "--tag", "v1.5.2",
                "--project-version", "1.5.2", "--v152-source-build-assets",
            ],
            capture_output=True, text=True, check=True,
        )
        self.assertIn("package_version=1.5.2", passed.stdout)
        for wrong_tag in ("v1.5.1", "v1.5.2-rc.1", "v1.5.3"):
            rejected = subprocess.run(
                [
                    sys.executable, str(SOURCE), "--tag", wrong_tag,
                    "--project-version", wrong_tag[1:].split("-")[0],
                    "--v152-source-build-assets",
                ],
                capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(rejected.returncode, 0)
        incompatible = subprocess.run(
            [
                sys.executable, str(SOURCE), "--tag", "v1.5.2",
                "--project-version", "1.5.2",
                "--v151-source-build-assets", "--v152-source-build-assets",
            ],
            capture_output=True, text=True, check=False,
        )
        self.assertNotEqual(incompatible.returncode, 0)

    def test_v153_requires_explicit_exact_stable_scope(self):
        require_v153_source_build_assets(resolve_release_version("v1.5.3", "1.5.3"))
        for tag in ("v1.5.2", "v1.5.3-rc.1", "v1.5.4", "v1.6.0"):
            version = tag[1:].split("-")[0]
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                require_v153_source_build_assets(resolve_release_version(tag, version))
        for flag in ("--windows-only-assets", "--v152-source-build-assets"):
            with self.subTest(flag=flag):
                rejected = subprocess.run(
                    [sys.executable, str(SOURCE), "--tag", "v1.5.3",
                     "--project-version", "1.5.3", flag, "--v153-source-build-assets"],
                    capture_output=True, text=True, check=False,
                )
                self.assertNotEqual(rejected.returncode, 0)
        accepted = subprocess.run(
            [sys.executable, str(SOURCE), "--tag", "v1.5.3",
             "--project-version", "1.5.3", "--v153-source-build-assets"],
            capture_output=True, text=True, check=True,
        )
        self.assertIn("package_version=1.5.3", accepted.stdout)

    def test_v154_has_separate_exact_scope(self):
        require_v154_source_build_assets(resolve_release_version("v1.5.4", "1.5.4"))
        for tag, version in (
            ("v1.5.3", "1.5.3"),
            ("v1.5.4-rc.1", "1.5.4"),
            ("v1.6.0", "1.6.0"),
        ):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                require_v154_source_build_assets(resolve_release_version(tag, version))
        accepted = subprocess.run(
            [sys.executable, str(SOURCE), "--tag", "v1.5.4",
             "--project-version", "1.5.4", "--v154-source-build-assets"],
            capture_output=True, text=True, check=True,
        )
        self.assertIn("package_version=1.5.4", accepted.stdout)
        rejected = subprocess.run(
            [sys.executable, str(SOURCE), "--tag", "v1.5.4",
             "--project-version", "1.5.4", "--v153-source-build-assets",
             "--v154-source-build-assets"],
            capture_output=True, text=True, check=False,
        )
        self.assertNotEqual(rejected.returncode, 0)

    def test_v160_has_its_own_exact_featured_release_scope(self):
        require_v160_source_build_assets(resolve_release_version("v1.6.0", "1.6.0"))
        for tag in ("v1.5.4", "v1.5.5", "v1.6.0-rc.1", "v1.6.1", "v2.0.0"):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                require_v160_source_build_assets(
                    resolve_release_version(tag, tag[1:].split("-")[0])
                )
        accepted = subprocess.run(
            [sys.executable, str(SOURCE), "--tag", "v1.6.0",
             "--project-version", "1.6.0", "--v160-source-build-assets"],
            capture_output=True, text=True, check=True,
        )
        self.assertIn("package_version=1.6.0", accepted.stdout)
        self.assertIn("prerelease=false", accepted.stdout)
        for flag in ("--windows-only-assets", "--v154-source-build-assets",
                     "--v15-source-build-assets"):
            with self.subTest(flag=flag):
                rejected = subprocess.run(
                    [sys.executable, str(SOURCE), "--tag", "v1.6.0",
                     "--project-version", "1.6.0",
                     "--v160-source-build-assets", flag],
                    capture_output=True, text=True, check=False,
                )
                self.assertNotEqual(rejected.returncode, 0)
        for tag in ("v1.5.4", "v1.6.0-rc.1", "v1.6.1"):
            denied = subprocess.run(
                [sys.executable, str(SOURCE), "--tag", tag,
                 "--project-version", tag[1:].split("-")[0],
                 "--v160-source-build-assets"],
                capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(denied.returncode, 0)

    def test_source_build_cli_requires_explicit_scope(self):
        accepted = subprocess.run(
            [
                sys.executable, str(SOURCE), "--tag", "v1.5.0",
                "--project-version", "1.5.0", "--v15-source-build-assets",
            ], capture_output=True, text=True, check=True,
        )
        self.assertIn("package_version=1.5.0", accepted.stdout)
        for args in (
            ["--tag", "v1.5.0-rc.1", "--project-version", "1.5.0"],
            ["--tag", "v1.5.1", "--project-version", "1.5.1"],
        ):
            result = subprocess.run(
                [sys.executable, str(SOURCE), *args, "--v15-source-build-assets"],
                capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(result.returncode, 0)
        conflict = subprocess.run(
            [sys.executable, str(SOURCE), "--tag", "v1.5.0",
             "--project-version", "1.5.0", "--windows-only-assets",
             "--v15-source-build-assets"],
            capture_output=True, text=True, check=False,
        )
        self.assertNotEqual(conflict.returncode, 0)
        self.assertIn("not allowed with argument", conflict.stderr)

    def test_legacy_windows_only_cli_blocks_1_5_stable(self):
        rejected = subprocess.run(
            [
                sys.executable,
                str(SOURCE),
                "--tag",
                "v1.5.0",
                "--project-version",
                "1.5.0",
                "--windows-only-assets",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(rejected.returncode, 0)
        self.assertIn("three-platform", rejected.stderr)
        allowed = subprocess.run(
            [
                sys.executable,
                str(SOURCE),
                "--tag",
                "v1.4.0",
                "--project-version",
                "1.4.0",
                "--windows-only-assets",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        self.assertIn("package_version=1.4.0", allowed.stdout)

    def test_tag_requires_matching_cmake_version(self):
        with self.assertRaisesRegex(ValueError, "does not match"):
            resolve_release_version("v1.4.0-beta.1", "1.3.0")

    def test_malformed_and_unsafe_tags_rejected(self):
        for tag in (
            "main",
            "1.4.0",
            "v1.4",
            "v1.4.0/",
            "v1.4.0-",
            "v1.4.0-alpha.",
            "v1.4.0-rc..1",
            "v1.4.0-beta/asset",
            "v1.4.0\nversion=evil",
        ):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                resolve_release_version(tag, "1.4.0")

    def test_cli_outputs_are_safe_for_github_actions(self):
        process = subprocess.run(
            [
                sys.executable,
                str(SOURCE),
                "--tag",
                "v1.4.0-beta.1",
                "--project-version",
                "1.4.0",
            ],
            check=True,
            capture_output=True,
            text=True,
        )
        self.assertEqual(
            process.stdout,
            "tag=v1.4.0-beta.1\n"
            "version=1.4.0-beta.1\n"
            "package_version=1.4.0\n"
            "prerelease=true\n",
        )


if __name__ == "__main__":
    unittest.main()
