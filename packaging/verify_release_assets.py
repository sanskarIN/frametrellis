# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
"""Verify the complete, extracted manual GitHub Release upload set.

This does NOT publish, sign or perform physical Windows media QA.
Run: python3 packaging/verify_release_assets.py --version 1.4.0 --directory release
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import stat
import tarfile
import zipfile
import unicodedata
from pathlib import Path, PurePosixPath

VERSION = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+$")
SUM_LINE = re.compile(r"^([0-9a-fA-F]{64})  (\S+)$")
SUFFIXES = (
    "windows-x64-setup.exe",
    "windows-x64.zip",
    "windows-x64.spdx.json",
    "windows-x64-third-party-sources.tar",
)


def safe_archive_name(name: str) -> bool:
    """Reject ambiguous archive paths before filesystem extraction."""
    if not name or name.startswith("/") or "\\" in name or ":" in name:
        return False
    parts = (name[:-1] if name.endswith("/") else name).split("/")
    return all(part not in ("", ".", "..") for part in parts)


def safe_windows_archive_name(name: str) -> bool:
    """Reject paths that Windows cannot extract without changing their identity."""
    if not safe_archive_name(name):
        return False
    reserved = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"}
    reserved.update(f"{prefix}{number}" for prefix in ("COM", "LPT")
                    for number in "123456789¹²³")
    for part in name.rstrip("/").split("/"):
        if (not part or part in {".", ".."} or part.endswith((" ", "."))
                or any(ord(char) < 32 or char in '<>:"|?*' for char in part)
                or part.split(".", 1)[0].upper() in reserved):
            return False
    return True


def normalized_archive_name(name: str) -> str:
    """Detect filesystem-equivalent Unicode and case-insensitive names."""
    return unicodedata.normalize("NFC", name.rstrip("/")).casefold()


def verify(directory: Path, version: str) -> list[str]:
    """Raise ValueError for mismatched assets or structurally unsafe archives."""
    if not VERSION.fullmatch(version):
        raise ValueError(f"Invalid numeric project version: {version!r}")
    if directory.is_symlink() or not directory.is_dir():
        raise ValueError(f"Release asset directory must be a real directory: {directory}")
    payloads = {f"FrameTrellis-{version}-{suffix}" for suffix in SUFFIXES}
    required = payloads | {"SHA256SUMS.txt"}
    found = {item.name for item in directory.iterdir()}
    unexpected = found - required - {"release-notes.md"}
    missing = required - found
    if missing or unexpected:
        raise ValueError(
            f"Release assets mismatch: missing={sorted(missing)}, unexpected={sorted(unexpected)}"
        )

    notes = directory / "release-notes.md"
    if notes.is_symlink() or (notes.exists() and
                              (not notes.is_file() or notes.stat().st_size == 0)):
        raise ValueError("Release notes must be a nonempty regular file when supplied")
    manifest = directory / "SHA256SUMS.txt"
    if manifest.is_symlink() or not manifest.is_file():
        raise ValueError("Checksum manifest must be a regular file, not a symbolic link")
    checksum_lines = manifest.read_text(encoding="utf-8").splitlines()
    checksums: dict[str, str] = {}
    for line in checksum_lines:
        match = SUM_LINE.fullmatch(line)
        if match is None:
            raise ValueError(f"Invalid checksum record: {line!r}")
        digest, name = match.groups()
        if name not in payloads or name in checksums:
            raise ValueError(f"Unexpected or duplicate manifest entry: {name}")
        checksums[name] = digest.lower()
    if set(checksums) != payloads:
        raise ValueError(
            f"Checksum manifest does not list exactly four payloads: {sorted(checksums)}"
        )

    for name in sorted(payloads):
        file = directory / name
        if file.is_symlink() or not file.is_file() or file.stat().st_size == 0:
            raise ValueError(f"Missing, empty, or unsafe payload: {name}")
        digest = hashlib.sha256()
        with file.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
        if digest.hexdigest() != checksums[name]:
            raise ValueError(f"SHA-256 mismatch: {name}")

    portable = directory / f"FrameTrellis-{version}-windows-x64.zip"
    with zipfile.ZipFile(portable) as archive:
        entries = archive.infolist()
        names = [item.filename for item in entries]
        if len(names) != len(set(names)):
            raise ValueError("Portable ZIP contains duplicate entry names")
        # Windows normally extracts into a case-insensitive filesystem. Distinct ZIP
        # members differing only by case must not silently overwrite each other.
        normalized_names = [normalized_archive_name(name) for name in names]
        if len(normalized_names) != len(set(normalized_names)):
            raise ValueError(
                "Portable ZIP contains case-insensitive duplicate or Unicode-colliding entries"
            )
        file_names = {normalized_archive_name(item.filename)
                      for item in entries if not item.is_dir()}
        for item in entries:
            if not safe_windows_archive_name(item.filename):
                raise ValueError(f"Unsafe portable ZIP entry: {item.filename}")
            mode = stat.S_IFMT(item.external_attr >> 16)
            if mode == stat.S_IFLNK:
                raise ValueError(f"Portable ZIP contains a symlink: {item.filename}")
            if mode not in (0, stat.S_IFDIR if item.is_dir() else stat.S_IFREG):
                raise ValueError(f"Portable ZIP contains a special file: {item.filename}")
            path = PurePosixPath(item.filename)
            if any(normalized_archive_name(str(parent)) in file_names
                   for parent in path.parents):
                raise ValueError(f"Portable ZIP has a file/directory conflict: {item.filename}")
            if (not item.is_dir() and path.name.casefold() in
                    {"frametrellis.exe", "frametrellis-render.exe"} and item.file_size == 0):
                raise ValueError(f"Portable ZIP contains an empty executable: {item.filename}")
        # The GUI starts the render process using its adjacent helper executable.
        # Checking only for the GUI lets a structurally valid ZIP pass even though
        # exporting every MP4 would fail after installation.
        executable_paths = {
            name: [PurePosixPath(item.filename) for item in entries
                   if not item.is_dir() and PurePosixPath(item.filename).name.casefold() == name]
            for name in ("frametrellis.exe", "frametrellis-render.exe")
        }
        if len(executable_paths["frametrellis.exe"]) != 1:
            raise ValueError("Portable ZIP must contain exactly one frametrellis.exe")
        if len(executable_paths["frametrellis-render.exe"]) != 1:
            raise ValueError("Portable ZIP must contain exactly one frametrellis-render.exe")
        gui_directory = executable_paths["frametrellis.exe"][0].parent
        helper_directory = executable_paths["frametrellis-render.exe"][0].parent
        if gui_directory != helper_directory:
            raise ValueError("Portable ZIP editor and render helper must share a directory")
        bad_member = archive.testzip()
        if bad_member:
            raise ValueError(f"Corrupt portable ZIP entry: {bad_member}")

    spdx = directory / f"FrameTrellis-{version}-windows-x64.spdx.json"
    document = json.loads(spdx.read_text(encoding="utf-8"))
    if not isinstance(document, dict) or document.get("spdxVersion") != "SPDX-2.3":
        raise ValueError("Missing or unsupported SPDX 2.3 document")
    packages = document.get("packages")
    if not isinstance(packages, list) or not any(
        isinstance(item, dict) and item.get("name") == "FrameTrellis"
        and item.get("versionInfo") == version for item in packages
    ):
        raise ValueError("SPDX document does not describe this FrameTrellis version")

    sources = directory / f"FrameTrellis-{version}-windows-x64-third-party-sources.tar"
    files_in_tar: dict[str, tarfile.TarInfo] = {}
    normalized_tar_names: set[str] = set()
    with tarfile.open(sources, mode="r:") as archive:
        for item in archive:
            if not safe_archive_name(item.name):
                raise ValueError(f"Unsafe corresponding-source TAR member: {item.name}")
            if not (item.isdir() or item.isfile()):
                raise ValueError(
                    f"Corresponding-source TAR contains a link or special file: {item.name}"
                )
            normalized = normalized_archive_name(item.name)
            if normalized in normalized_tar_names:
                raise ValueError(f"Duplicate corresponding-source TAR member: {item.name}")
            normalized_tar_names.add(normalized)
            if item.isfile():
                files_in_tar[item.name] = item
        suffix = "-sources.json"
        inventory_paths = [name for name in files_in_tar
                           if PurePosixPath(name).name.casefold().endswith(suffix)]
        inventory_name = f"FrameTrellis-{version}-windows-x64{suffix}"
        if (len(inventory_paths) != 1 or
                PurePosixPath(inventory_paths[0]).name != inventory_name):
            raise ValueError("Corresponding-source TAR must contain exactly one matching inventory")
        inventory_path = inventory_paths[0]
        member = files_in_tar[inventory_path]
        if not 0 < member.size <= (1 << 20):
            raise ValueError("Invalid source inventory size")
        stream = archive.extractfile(member)
        if stream is None:
            raise ValueError("Unreadable source inventory")
        with stream:
            try:
                inventory = json.loads(stream.read())
            except (UnicodeError, ValueError) as exc:
                raise ValueError("Invalid source inventory JSON") from exc
        if not isinstance(inventory, dict) or inventory.get("version") != version:
            raise ValueError("Wrong source inventory version")
        listed = inventory.get("archives")
        if not isinstance(listed, list) or not listed:
            raise ValueError("Source inventory must list source packages")
        expected = set()
        normalized = set()
        parent = PurePosixPath(inventory_path).parent
        for name in listed:
            if (not isinstance(name, str) or not safe_archive_name(name) or "/" in name
                    or not name.endswith(".src.tar.zst")):
                raise ValueError("Invalid source inventory archive name")
            key = normalized_archive_name(name)
            if key in normalized:
                raise ValueError("Duplicate source inventory archive name")
            normalized.add(key)
            expected.add((parent / name).as_posix())
        actual = set(files_in_tar) - {inventory_path}
        if actual != expected:
            raise ValueError(f"Source inventory membership mismatch: "
                             f"missing={sorted(expected - actual)}, "
                             f"extra={sorted(actual - expected)}")
        if any(files_in_tar[name].size <= 0 for name in expected):
            raise ValueError("Corresponding-source TAR contains an empty source package")
    return sorted(payloads)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="Exact numeric CMake version, e.g. 1.4.0")
    parser.add_argument(
        "--directory", type=Path, required=True, help="Extracted release asset folder"
    )
    args = parser.parse_args()
    try:
        assets = verify(args.directory, args.version)
    except (OSError, ValueError, tarfile.TarError, zipfile.BadZipFile) as exc:
        parser.exit(1, f"Release verification FAILED: {exc}\n")
    print(
        f"Release verification PASSED: {len(assets)} SHA-256 matches; portable ZIP, "
        "SPDX document, corresponding-source TAR and filenames checked."
    )


if __name__ == "__main__":
    main()
