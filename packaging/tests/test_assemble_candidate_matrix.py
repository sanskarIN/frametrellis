# SPDX-License-Identifier: GPL-3.0-or-later
"""Network-free acceptance and rejection tests for future 14-file candidate assembly."""
from __future__ import annotations

import hashlib
import io
import json
import os
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "assemble_candidate_matrix.py"
sys.path.insert(0, str(SCRIPT.parent))
from assemble_candidate_matrix import assemble, platform_names  # noqa: E402
from verify_candidate_matrix import verify  # noqa: E402

VERSION = "1.5.0"
COMMIT = "a" * 40


def valid_payload(name: str) -> bytes:
    if name.endswith(".spdx.json"):
        app = "SPDXRef-Package-FrameTrellis"
        codec = "SPDXRef-Package-TestCodec"
        return json.dumps({
            "spdxVersion": "SPDX-2.3", "dataLicense": "CC0-1.0",
            "SPDXID": "SPDXRef-DOCUMENT", "name": "Synthetic candidate",
            "documentNamespace": "https://example.org/test/assembly",
            "creationInfo": {"created": "2026-11-13T00:00:00Z",
                             "creators": ["Tool: test-assembler"]},
            "packages": [
                {"SPDXID": app, "name": "FrameTrellis", "versionInfo": VERSION,
                 "licenseDeclared": "GPL-3.0-or-later",
                 "licenseConcluded": "GPL-3.0-or-later",
                 "downloadLocation": "https://github.com/sanskarIN/frametrellis"},
                {"SPDXID": codec, "name": "SyntheticCodec", "versionInfo": "1.0.0",
                 "licenseDeclared": "MIT", "licenseConcluded": "MIT",
                 "downloadLocation": "https://example.org/source"},
            ],
            "relationships": [
                {"spdxElementId": "SPDXRef-DOCUMENT", "relationshipType": "DESCRIBES",
                 "relatedSpdxElement": app},
                {"spdxElementId": app, "relationshipType": "CONTAINS",
                 "relatedSpdxElement": codec},
            ],
        }).encode("utf-8")
    if name.endswith(".zip"):
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            archive.writestr("FrameTrellis/frametrellis.exe", b"gui")
            archive.writestr("FrameTrellis/frametrellis-render.exe", b"render")
        return data.getvalue()
    if name.endswith("-third-party-sources.tar"):
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode="w") as archive:
            info = tarfile.TarInfo("source/README.txt")
            info.size = 12
            archive.addfile(info, io.BytesIO(b"test sources"))
        return data.getvalue()
    if name.endswith(".AppImage"):
        return b"\x7fELF" + b"sample appimage"
    if name.endswith(".dmg"):
        return b"sample dmg" + b"0" * 502 + b"koly" + b"0" * 508
    if name.endswith("-setup.exe"):
        return b"MZ" + b"sample installer"
    raise AssertionError(f"unknown fixture: {name}")


def create_stages(root: Path) -> dict[str, Path]:
    stages: dict[str, Path] = {}
    for platform in ("windows-x64", "linux-x86_64", "macos-arm64", "macos-x86_64"):
        directory = root / platform
        directory.mkdir()
        (directory / "SOURCE_COMMIT.txt").write_bytes((COMMIT + "\n").encode("ascii"))
        for filename in platform_names(VERSION, platform):
            (directory / filename).write_bytes(valid_payload(filename))
        stages[platform] = directory
    return stages


class CandidateAssemblerTests(unittest.TestCase):
    def test_complete_four_stage_bundle_is_verified(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            appimage = stages["linux-x86_64"] / f"FrameTrellis-{VERSION}-linux-x86_64.AppImage"
            appimage.chmod(0o755)
            out = root / "final"
            self.assertEqual(len(assemble(VERSION, COMMIT, stages, out)), 13)
            if os.name != "nt":
                self.assertTrue((out / appimage.name).stat().st_mode & 0o100)
            self.assertEqual(len(verify(out, VERSION)), 13)
            self.assertEqual(len(list(out.iterdir())), 14)
            self.assertFalse((out / "SOURCE_COMMIT.txt").exists())
            self.assertFalse((out / "INCOMPLETE-DO-NOT-PUBLISH").exists())
            lines = (out / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(lines), 13)
            for line in lines:
                digest, filename = line.split("  ", 1)
                self.assertEqual(digest, hashlib.sha256((out / filename).read_bytes()).hexdigest())

    def test_cross_arch_source_mismatch_rejected_before_output(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            (stages["macos-x86_64"] / "SOURCE_COMMIT.txt").write_bytes(b"b" * 40 + b"\n")
            with self.assertRaisesRegex(ValueError, "macos-x86_64.*mismatched"):
                assemble(VERSION, COMMIT, stages, root / "final")
            self.assertFalse((root / "final").exists())

    def test_missing_component_and_experimental_payload_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            name = f"FrameTrellis-{VERSION}-linux-x86_64.AppImage"
            (stages["linux-x86_64"] / name).unlink()
            (stages["linux-x86_64"] / "FrameTrellis-linux-EXPERIMENTAL.AppImage").write_bytes(
                b"experiment"
            )
            with self.assertRaisesRegex(ValueError, "missing or unexpected"):
                assemble(VERSION, COMMIT, stages, root / "final")
            self.assertFalse((root / "final").exists())

    def test_source_evidence_needs_exact_newline(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            for ending in (b"", b"\r\n", b"\n\n"):
                with self.subTest(ending=ending):
                    evidence = stages["windows-x64"] / "SOURCE_COMMIT.txt"
                    evidence.write_bytes(COMMIT.encode("ascii") + ending)
                    output = root / "final"
                    with self.assertRaisesRegex(ValueError, "windows-x64.*noncanonical"):
                        assemble(VERSION, COMMIT, stages, output)
                    self.assertFalse(output.exists())

    def test_existing_candidate_is_never_overwritten(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            output = root / "final"
            output.mkdir()
            (output / "private.txt").write_text("keep this", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "Refusing to overwrite"):
                assemble(VERSION, COMMIT, stages, output)
            self.assertEqual((output / "private.txt").read_text(), "keep this")

    def test_output_inside_source_stage_is_rejected_before_any_mutation(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            source = stages["linux-x86_64"]
            before = {entry.name for entry in source.iterdir()}
            output = source / "candidate"
            with self.assertRaisesRegex(ValueError, "inside a source stage"):
                assemble(VERSION, COMMIT, stages, output)
            self.assertFalse(output.exists())
            self.assertEqual({entry.name for entry in source.iterdir()}, before)

    def test_output_path_with_parent_traversal_is_also_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            output = root / "windows-x64" / ".." / "macos-arm64" / "candidate"
            with self.assertRaisesRegex(ValueError, "inside a source stage"):
                assemble(VERSION, COMMIT, stages, output)
            self.assertFalse((stages["macos-arm64"] / "candidate").exists())

    def test_rejects_invalid_matching_hash_zip_and_marks_incomplete(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            name = f"FrameTrellis-{VERSION}-windows-x64.zip"
            (stages["windows-x64"] / name).write_bytes(b"PKfake-not-a-real-zip")
            output = root / "final"
            with self.assertRaises(zipfile.BadZipFile):
                assemble(VERSION, COMMIT, stages, output)
            self.assertTrue((output / "INCOMPLETE-DO-NOT-PUBLISH").is_file())
            with self.assertRaisesRegex(ValueError, "unexpected"):
                verify(output, VERSION)

    def test_symlinked_payload_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            stages = create_stages(root)
            name = f"FrameTrellis-{VERSION}-linux-x86_64.AppImage"
            file = stages["linux-x86_64"] / name
            file.unlink()
            try:
                file.symlink_to("SOURCE_COMMIT.txt")
            except OSError as exc:
                if os.name == "nt" and exc.winerror == 1314:
                    self.skipTest("This Windows runner lacks permission to create symlinks")
                raise
            with self.assertRaisesRegex(ValueError, "Unsafe"):
                assemble(VERSION, COMMIT, stages, root / "final")


if __name__ == "__main__":
    unittest.main()
