# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate and verify local editing proxies without replacing source media."""

import argparse
import hashlib
import json
import os
from fractions import Fraction
from pathlib import Path
import re
import subprocess
import sys
import tempfile


VERSION = 1
PRESETS = {
    "draft": (360, 28),
    "balanced": (540, 24),
    "review": (720, 20),
}
HEX64 = re.compile(r"[0-9a-f]{64}\Z")


class ProxyError(RuntimeError):
    """The input or cache could not be certified."""


def run(*command):
    try:
        return subprocess.run(command, text=True, stdout=subprocess.PIPE, check=True).stdout
    except (OSError, subprocess.CalledProcessError) as exc:
        raise ProxyError(f"{command[0]} failed") from exc


def identity(path):
    """Hash the bytes and reject mutations during the read."""
    h = hashlib.sha256()
    with path.open("rb") as stream:
        before = os.fstat(stream.fileno())
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
        after = os.fstat(stream.fileno())
        # Compare handles on every platform; path stat and handle stat can
        # disagree for unchanged Windows files. Keep the first handle open
        # while checking that the path still refers to the same file.
        with path.open("rb") as binding:
            bound = os.fstat(binding.fileno())

    def fields(stat):
        return stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns

    if fields(before) != fields(after) or fields(before) != fields(bound):
        raise ProxyError("media changed while reading")
    return {"size": before.st_size, "sha256": h.hexdigest()}


def probe(ffprobe, path):
    raw = run(ffprobe, "-v", "error", "-show_streams", "-of", "json", str(path))
    return json.loads(raw)["streams"]


def signatures(ffprobe, ffmpeg, path):
    """CFR, zero-start, one video and optional one unmodified audio stream."""
    streams = probe(ffprobe, path)
    videos = [s for s in streams if s["codec_type"] == "video"]
    audios = [s for s in streams if s["codec_type"] == "audio"]
    if len(videos) != 1 or len(audios) > 1 or len(streams) != len(videos) + len(audios):
        raise ProxyError("need one video, zero or one audio, and no other streams")
    v = videos[0]
    if v.get("disposition", {}).get("attached_pic") or any(
        "rotation" in side for side in v.get("side_data_list", [])
    ) or v.get("field_order", "unknown") not in ("progressive", "unknown"):
        raise ProxyError("attached pictures, rotated, and interlaced video are unsupported")
    rate = Fraction(v["r_frame_rate"])
    tick = Fraction(v["time_base"])
    if not 1 <= rate <= 240 or tick <= 0 or tick * rate >= Fraction(1, 2):
        raise ProxyError("video rate/timebase is not supported")
    # Decode timestamps in display order. A container can advertise a plausible
    # average rate for VFR, so the metadata rate alone cannot certify sync.
    count = 0
    try:
        with subprocess.Popen(
            [ffprobe, "-v", "error", "-select_streams", "v:0",
             "-show_entries", "frame=best_effort_timestamp", "-of", "csv=p=0", str(path)],
            stdout=subprocess.PIPE, text=True,
        ) as reader:
            assert reader.stdout is not None
            for line in reader.stdout:
                # Some ffprobe versions print separate blank side-data lines.
                value = line.strip().split(",", 1)[0]
                if not value:
                    continue
                if (not value.lstrip("-").isdigit() or
                        abs(int(value) * tick - count / rate) > tick):
                    reader.kill()
                    raise ProxyError("unsupported variable, missing, or shifted video timestamps")
                count += 1
            if reader.wait() != 0 or count == 0:
                raise ProxyError("cannot certify video timestamps")
    except OSError as exc:
        raise ProxyError("ffprobe is unavailable") from exc
    # Duration includes the last frame, which the timestamp sequence alone
    # cannot prove. Reject ambiguous source durations instead of guessing.
    if abs(Fraction(v["duration_ts"]) * tick - count / rate) > tick:
        raise ProxyError("video stream duration differs from its frame grid")
    audio = None
    if audios:
        a = audios[0]
        a_tick = Fraction(a["time_base"])
        audio = {
            "codec": a["codec_name"],
            "rate": int(a["sample_rate"]),
            "channels": a["channels"],
            "start": str(Fraction(a["start_pts"]) * a_tick),
            "duration": str(Fraction(a["duration_ts"]) * a_tick),
            "payload": run(
                ffmpeg, "-nostdin", "-v", "error", "-i", str(path), "-map", "0:a:0",
                "-c", "copy", "-f", "hash", "-hash", "sha256", "-",
            ).strip(),
        }
    shape = (v["width"], v["height"])
    aspect = v.get("sample_aspect_ratio", "1:1")
    if aspect in ("N/A", "0:1"):
        aspect = "1:1"
    color = {key: v.get(key, "unknown") for key in
             ("color_range", "color_space", "color_transfer", "color_primaries")}
    if color["color_transfer"] in ("smpte2084", "arib-std-b67") or v.get("pix_fmt") != "yuv420p":
        raise ProxyError("only SDR 8-bit YUV420 video is supported")
    return {"rate": str(rate), "frames": count, "audio": audio, "shape": shape,
            "aspect": aspect, "color": color}


def cache_key(source_id, preset, encoder):
    data = (VERSION, source_id, preset, encoder)
    return hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()


def validate_entry(entry, source_id, preset, encoder):
    if entry.is_symlink() or not entry.is_dir():
        raise ProxyError("invalid cache entry directory")
    movie = entry / "proxy.mov"
    manifest = entry / "manifest.json"
    if any(p.is_symlink() or not p.is_file() for p in (movie, manifest)):
        raise ProxyError("incomplete or redirected cache entry")
    if manifest.stat().st_size > 32768:
        raise ProxyError("oversized proxy manifest")
    receipt = json.loads(manifest.read_text(encoding="utf-8"))
    if (not isinstance(receipt, dict) or receipt.get("source") != source_id or
            receipt.get("preset") != preset or
            receipt.get("schema") != VERSION or receipt.get("encoder") != encoder or
            receipt.get("proxy") != identity(movie)):
        raise ProxyError("cache entry validation failed")
    return movie


def encoder_version(ffmpeg):
    lines = run(ffmpeg, "-version").splitlines()
    if not lines or not lines[0].startswith("ffmpeg version "):
        raise ProxyError("cannot identify FFmpeg encoder")
    return lines[0]


def make_proxy(source, cache, preset, ffmpeg="ffmpeg", ffprobe="ffprobe", progress=False):
    source = source.resolve(strict=True)
    if not source.is_file():
        raise ProxyError("source must be a regular file")
    cache = cache.resolve()
    if source.is_relative_to(cache):
        raise ProxyError("original media must be outside the disposable proxy cache")
    cache.mkdir(parents=True, exist_ok=True)
    source_id = identity(source)
    encoder = encoder_version(ffmpeg)
    key = cache_key(source_id, preset, encoder)
    entry = cache / key
    if entry.exists() or entry.is_symlink():
        return validate_entry(entry, source_id, preset, encoder), True, source_id

    source_sig = signatures(ffprobe, ffmpeg, source)
    w, h = source_sig["shape"]
    limit, quality = PRESETS[preset]
    # Scale by a common factor, with even dimensions required by YUV420.
    # FFmpeg's scale filter adjusts sample aspect to keep the display ratio.
    factor = min(Fraction(1), Fraction(limit, h), Fraction(2 * limit, w))
    if factor >= 1:
        raise ProxyError("source already fits the proxy profile")
    vw, vh = int(w * factor) & ~1, int(h * factor) & ~1
    if vw < 2 or vh < 2:
        raise ProxyError("scaled dimensions are below two pixels")
    numerator = Fraction(source_sig["rate"]).numerator
    if numerator > 2_000_000:
        raise ProxyError("frame-rate numerator exceeds the proxy timescale limit")
    timescale = numerator * 100
    with tempfile.TemporaryDirectory(prefix=".stage-", dir=cache) as stage:
        build = Path(stage) / "ready"
        build.mkdir()
        movie = build / "proxy.mov"
        color_flags = []
        for name, value in source_sig["color"].items():
            if value != "unknown":
                options = {"color_space": "colorspace", "color_transfer": "color_trc"}
                color_flags.extend(("-" + options.get(name, name), value))
        progress_args = ("-progress", "pipe:2") if progress else ()
        run(
            ffmpeg, "-nostdin", "-v", "error", *progress_args, "-filter_threads", "1",
            "-i", str(source), "-map", "0:v:0",
            "-map", "0:a:0?", "-map_metadata", "-1", "-map_chapters", "-1",
            "-vf", f"scale={vw}:{vh}", "-c:v", "libx264", "-preset", "veryfast",
            "-g", "12", "-bf", "0", "-crf", str(quality), "-pix_fmt", "yuv420p",
            *color_flags, "-fps_mode", "passthrough", "-video_track_timescale", str(timescale),
            "-threads:v", "2", "-c:a", "copy", str(movie),
        )
        proxy_sig = signatures(ffprobe, ffmpeg, movie)
        if any(proxy_sig[k] != source_sig[k] for k in ("rate", "frames", "audio", "color")):
            raise ProxyError("proxy frame grid, audio payload/timing, or color changed")
        src_dar = Fraction(source_sig["aspect"].replace(":", "/")) * Fraction(w, h)
        proxy_dar = Fraction(proxy_sig["aspect"].replace(":", "/")) * Fraction(vw, vh)
        if proxy_sig["shape"] != (vw, vh) or src_dar != proxy_dar:
            raise ProxyError("proxy dimensions or display aspect changed")
        if identity(source) != source_id:
            raise ProxyError("original changed while proxy was generated")
        manifest = {"schema": VERSION, "source": source_id, "preset": preset,
                    "encoder": encoder, "proxy": identity(movie),
                    "source_video": source_sig, "proxy_video": proxy_sig}
        (build / "manifest.json").write_text(
            json.dumps(manifest, sort_keys=True) + "\n", encoding="utf-8",
        )
        try:
            build.rename(entry)
        except OSError:
            if not entry.exists():
                raise
            # Concurrent generators can finish together; never mix their files.
            return validate_entry(entry, source_id, preset, encoder), True, source_id
    return validate_entry(entry, source_id, preset, encoder), False, source_id


def verified_original(path, cache, expected):
    path = path.resolve(strict=True)
    if path.is_relative_to(cache):
        raise ProxyError("original cannot be a file inside the proxy cache")
    if not path.is_file():
        raise ProxyError("source must be a regular file")
    if not HEX64.fullmatch(expected):
        raise ProxyError("invalid source identity")
    source_id = identity(path)
    if source_id["sha256"] != expected:
        raise ProxyError("original media does not match source identity")
    return path, source_id


def export_original(path, cache, expected):
    """Return only the exact original, including after an explicit relink."""
    original, _ = verified_original(path, cache.resolve(), expected)
    return original


def resolve_preview(path, cache, expected, preset, ffmpeg="ffmpeg"):
    """Select a verified preview without creating or repairing cache entries."""
    cache = cache.resolve()
    original, source_id = verified_original(path, cache, expected)

    def selection(media, reason):
        return {"preview": str(media), "kind": "original" if media == original else "proxy",
                "source": source_id, "reason": reason}

    # The original has already been verified. Any uncertainty in the disposable
    # cache can therefore fall back to that original rather than blocking playback.
    if not cache.is_dir():
        return selection(original, "cache_miss")
    try:
        encoder = encoder_version(ffmpeg)
    except ProxyError:
        return selection(original, "encoder_unavailable")
    entry = cache / cache_key(source_id, preset, encoder)
    if not entry.exists() and not entry.is_symlink():
        return selection(original, "cache_miss")
    try:
        movie = validate_entry(entry, source_id, preset, encoder)
    except (ProxyError, OSError, ValueError):
        return selection(original, "cache_invalid")
    return selection(movie, None)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, required=True)
    commands = parser.add_subparsers(dest="action", required=True)
    create = commands.add_parser("generate")
    create.add_argument("source", type=Path)
    create.add_argument("--preset", choices=PRESETS, default="balanced")
    create.add_argument("--progress", action="store_true", help="emit FFmpeg progress on stderr")
    preview = commands.add_parser("resolve-preview")
    preview.add_argument("source", type=Path)
    preview.add_argument("--sha256", required=True)
    preview.add_argument("--preset", choices=PRESETS, default="balanced")
    export = commands.add_parser("export-source")
    export.add_argument("source", type=Path)
    export.add_argument("--sha256", required=True)
    args = parser.parse_args(argv)
    try:
        if args.action == "generate":
            movie, hit, source = make_proxy(
                args.source, args.cache, args.preset, progress=args.progress,
            )
            result = {"preview": str(movie), "cache_hit": hit, "source": source}
        elif args.action == "resolve-preview":
            result = resolve_preview(args.source, args.cache, args.sha256, args.preset)
        else:
            original = export_original(args.source, args.cache, args.sha256)
            result = {"export_original": str(original)}
        print(json.dumps(result, sort_keys=True))
        return 0
    except KeyboardInterrupt:
        print("proxy: interrupted", file=sys.stderr)
        return 130
    except (ProxyError, OSError, ValueError, KeyError, ZeroDivisionError) as exc:
        print(f"proxy: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
