# SPDX-License-Identifier: GPL-3.0-or-later
"""Independently inspect a rendered MP4 with FFprobe and decode it with FFmpeg.

FFprobe counts actually decoded picture frames; FFmpeg independently decodes
video and audio. Long physical test footage may exceed the 60-second CI default.
Use --decode-timeout-seconds to bound each independent full decode.

This is a release *regression gate*: FrameTrellis's own media probe cannot
substitute for a second implementation checking the output bitstream. Tests
use synthetic, locally generated media only; they never upload user footage.
"""
from __future__ import annotations

import argparse
import json
import math
import re
import subprocess
import sys
from fractions import Fraction
from pathlib import Path

VIDEO_CODECS = {"h264", "mpeg4"}
AUDIO_CODEC = "aac"
VOLUME = re.compile(r"mean_volume:\s*(-?(?:inf|\d+(?:\.\d+)?))\s*dB", re.I)


# Order is range, matrix, transfer and primaries, not just the matrix.
COLOR_PROFILES = {
    "bt709-limited": ("tv", "bt709", "bt709", "bt709"),
    "bt709-full": ("pc", "bt709", "bt709", "bt709"),
    "bt2020-pq-limited": ("tv", "bt2020nc", "smpte2084", "bt2020"),
    "bt2020-hlg-limited": ("tv", "bt2020nc", "arib-std-b67", "bt2020"),
}
COLOR_FIELDS = ("color_range", "color_space", "color_transfer", "color_primaries")
# Planar 8-bit BT.709 legal-range Y', Cb, Cr. Derived from ITU-R BT.709-6,
# Tables 3–4: Y'=0.2126 R'+0.7152 G'+0.0722 B'; Y uses 16+219*Y',
# Cb uses 128+224*(B'-Y')/1.8556, Cr uses 128+224*(R'-Y')/1.5748.
# Row-major chart layout, with full-scale nonlinear primary inputs.
CHART_CODES = (
    ("black", (16, 128, 128)), ("white", (235, 128, 128)),
    ("red", (63, 102, 240)), ("green", (173, 42, 26)),
    ("blue", (32, 240, 118)), ("gray", (126, 128, 128)),
)
CHART_RADIUS = 8
CHART_MAX_PIXELS = 8192 * 4320
CHART_MAX_ALLOC = 64 * 1024 * 1024


def color_metadata_problems(video: dict, expected_profile: str) -> list[str]:
    """An unspecified field cannot prove an explicit color contract."""
    if expected_profile not in COLOR_PROFILES:
        return [f"unknown expected color profile: {expected_profile!r}"]
    return [
        f"{field}: got {video.get(field)!r}; expected {value!r} for {expected_profile}"
        for field, value in zip(COLOR_FIELDS, COLOR_PROFILES[expected_profile], strict=True)
        if video.get(field) != value
    ]


def chart_dimensions_supported(width: int, height: int) -> bool:
    return (
        width >= 96 and height >= 64 and width % 2 == 0 and height % 2 == 0
        and width * height <= CHART_MAX_PIXELS
    )


def chart_problems(frame: bytes, width: int, height: int) -> list[str]:
    """Compare exact mean absolute code errors at the centers of six patches.

    Use native planes; an RGB or automatic range conversion could repair a
    broken input and defeat the check. Excluding borders avoids chroma bleed.
    """
    if not chart_dimensions_supported(width, height):
        return ["unsupported dimensions for 8-bit YUV420P calibration"]
    luma_size = width * height
    chroma_size = luma_size // 4
    if len(frame) != luma_size + 2 * chroma_size:
        return ["calibration decode did not return exactly one YUV420P frame"]
    problems = []
    planes = ((0, width, 1), (luma_size, width // 2, 2),
              (luma_size + chroma_size, width // 2, 2))
    for index, (name, codes) in enumerate(CHART_CODES):
        x = ((2 * (index % 3) + 1) * width // 6) & ~1
        y = ((2 * (index // 3) + 1) * height // 4) & ~1
        for channel, expected, (offset, stride, scale) in zip(
            ("Y", "Cb", "Cr"), codes, planes, strict=True
        ):
            radius = CHART_RADIUS // scale
            left, top = x // scale - radius, y // scale - radius
            size = 2 * radius
            error = 0
            for row in range(top, top + size):
                pos = offset + row * stride + left
                error += sum(abs(code - expected) for code in frame[pos:pos + size])
            samples = size * size
            if error > 4 * samples:
                problems.append(
                    f"calibration {name} {channel}: mean absolute error "
                    f"{error / samples:.2f} codes (maximum 4; target {expected})"
                )
    return problems


def verify_color_chart(media: Path, width: int, height: int, timeout: int) -> list[str]:
    if not chart_dimensions_supported(width, height):
        return ["unsupported dimensions for 8-bit YUV420P calibration"]
    try:
        result = subprocess.run([
            "ffmpeg", "-hide_banner", "-nostdin", "-xerror", "-v", "error",
            "-max_alloc", str(CHART_MAX_ALLOC), "-threads", "1", "-noautorotate",
            "-i", str(media), "-map", "0:v:0", "-an", "-sn", "-dn", "-frames:v", "1",
            "-c:v", "rawvideo", "-threads", "1", "-pix_fmt", "+yuv420p", "-f", "rawvideo", "-",
        ], capture_output=True, timeout=timeout, check=False)
    except (OSError, subprocess.TimeoutExpired) as exc:
        return [f"cannot decode the calibration frame: {exc}"]
    if result.returncode:
        return [f"cannot decode calibration without conversion: "
                f"{result.stderr.decode(errors='replace').strip()[-400:]}"]
    return chart_problems(result.stdout, width, height)


def parse_rate(value: object) -> Fraction | None:
    """Parse FFprobe rational FPS, including an absent/unknown 0/0 rate."""
    try:
        rate = Fraction(str(value))
    except (ValueError, ZeroDivisionError, TypeError):
        return None
    return rate if rate > 0 else None


def probe_problems(
    info: object, expected_fps: Fraction, width: int, height: int, duration: float,
    *, color_profile: str | None = None,
) -> list[str]:
    """Check exact streams/ratio, expected visual shape and final file duration."""
    if not isinstance(info, dict):
        return ["FFprobe did not return a JSON object"]
    streams = info.get("streams")
    container = info.get("format")
    if not isinstance(streams, list) or not isinstance(container, dict):
        return ["FFprobe omitted streams or container metadata"]
    videos = [s for s in streams if isinstance(s, dict) and s.get("codec_type") == "video"]
    audios = [s for s in streams if isinstance(s, dict) and s.get("codec_type") == "audio"]
    problems: list[str] = []
    if len(videos) != 1:
        problems.append(f"expected exactly one video stream, found {len(videos)}")
    if len(audios) != 1:
        problems.append(f"expected exactly one audio stream, found {len(audios)}")
    if "mp4" not in str(container.get("format_name", "")):
        problems.append("output is not an MP4 container")
    if len(videos) == 1:
        video = videos[0]
        if video.get("codec_name") not in VIDEO_CODECS:
            problems.append(f"unexpected video codec: {video.get('codec_name')}")
        if video.get("width") != width or video.get("height") != height:
            problems.append(
                f"video dimensions {video.get('width')}x{video.get('height')}; "
                f"expected {width}x{height}"
            )
        rate = parse_rate(video.get("avg_frame_rate")) or parse_rate(video.get("r_frame_rate"))
        if rate != expected_fps:
            problems.append(f"video frame rate {rate}; expected {expected_fps}")
        if color_profile is not None:
            problems.extend(color_metadata_problems(video, color_profile))
    if len(audios) == 1:
        audio = audios[0]
        if audio.get("codec_name") != AUDIO_CODEC:
            problems.append(f"unexpected audio codec: {audio.get('codec_name')}; expected AAC")
        try:
            sample_rate = int(audio.get("sample_rate", 0))
            channels = int(audio.get("channels", 0))
        except (ValueError, TypeError):
            sample_rate, channels = 0, 0
        if sample_rate < 8000 or not 1 <= channels <= 8:
            problems.append(f"invalid decoded audio layout: {sample_rate} Hz, {channels} channels")
    try:
        actual_duration = float(container.get("duration"))
    except (ValueError, TypeError):
        actual_duration = float("nan")
    # A percentage-only tolerance could accept a 30-minute output that ends
    # 30+ seconds early. Allow codec/container rounding but never more than
    # two seconds of missing or extra footage on a long physical export.
    tolerance = min(2.0, max(0.2, duration * 0.02))
    if not math.isfinite(actual_duration) or abs(actual_duration - duration) > tolerance:
        problems.append(
            f"container duration {actual_duration} s; expected {duration:.3f} +/- {tolerance:.3f} s"
        )
    # The container duration can be set by the longer stream even when the
    # other stream terminates early. MP4 stream durations must independently
    # agree with the requested render length.
    for name, matching in (("video", videos), ("audio", audios)):
        if len(matching) != 1:
            continue
        try:
            stream_duration = float(matching[0].get("duration"))
        except (ValueError, TypeError, OverflowError):
            stream_duration = float("nan")
        if not math.isfinite(stream_duration) or stream_duration <= 0 or (
            abs(stream_duration - duration) > tolerance
        ):
            problems.append(
                f"{name} stream duration {stream_duration} s; "
                f"expected {duration:.3f} +/- {tolerance:.3f} s"
            )
    return problems


def mean_volume_dbfs(ffmpeg_output: str) -> float | None:
    """Return None when the decode did not emit a volumedetect summary."""
    matches = VOLUME.findall(ffmpeg_output)
    if not matches:
        return None
    try:
        return float(matches[-1])
    except ValueError:
        return None


def decoded_video_frame_count(probe: object) -> int | None:
    """Read an FFprobe decoded-frame count, not metadata or muxer progress.

    -count_frames decodes the input streams; it cannot manufacture frame counts
    through output-frame duplication or synchronisation.
    """
    if not isinstance(probe, dict):
        return None
    streams = probe.get("streams")
    if not isinstance(streams, list):
        return None
    videos = [stream for stream in streams
              if isinstance(stream, dict) and stream.get("codec_type") == "video"]
    if len(videos) != 1:
        return None
    raw = videos[0].get("nb_read_frames")
    if (not isinstance(raw, str) or not raw.isascii()
            or not raw.isdecimal() or len(raw) > 18):
        return None
    count = int(raw)
    return count if count > 0 else None


def run_command(arguments: list[str], timeout: int = 60) -> subprocess.CompletedProcess[str]:
    try:
        return subprocess.run(
            arguments, capture_output=True, text=True, errors="replace",
            timeout=timeout, check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise RuntimeError(f"Cannot execute {arguments[0]}: {exc}") from exc


def verify(
    media: Path,
    fps: Fraction,
    width: int,
    height: int,
    duration: float,
    min_mean_dbfs: float,
    decode_timeout_seconds: int = 60,
    *, color_profile: str | None = None,
    bt709_chart: bool = False,
    expected_frames: int | None = None,
) -> list[str]:
    problems: list[str] = []
    if bt709_chart and color_profile != "bt709-limited":
        return ["the calibration chart requires an explicit bt709-limited color profile"]
    if not media.is_file() or media.stat().st_size < 1024:
        return ["rendered media is missing or too small"]
    color_entries = "," + ",".join(COLOR_FIELDS) if color_profile else ""
    probe = run_command([
        "ffprobe", "-v", "error", "-count_frames", "-i", str(media),
        "-show_entries",
        "stream=codec_type,codec_name,width,height,avg_frame_rate,r_frame_rate,"
        f"sample_rate,channels,duration,nb_read_frames{color_entries}:format=format_name,duration",
        "-of", "json",
    ], timeout=decode_timeout_seconds)
    if probe.returncode:
        return [f"FFprobe could not read the MP4: {probe.stderr.strip()[-400:]}"]
    try:
        info = json.loads(probe.stdout)
    except json.JSONDecodeError as exc:
        return [f"FFprobe returned malformed JSON: {exc}"]
    problems.extend(probe_problems(info, fps, width, height, duration, color_profile=color_profile))
    if problems:
        return problems
    decoded = decoded_video_frame_count(info)
    if decoded is None:
        problems.append("FFprobe did not report a valid decoded video frame count")
    else:
        expected = fps * Fraction(str(duration)) if expected_frames is None else expected_frames
        # Duration-only checks allow the existing container and encoder rounding.
        # Known export ranges can require their exact decoded frame count.
        tolerance_frames = 2 if expected_frames is None else 0
        if abs(decoded - expected) > tolerance_frames:
            problems.append(
                f"decoded video frame count {decoded}; expected "
                f"{expected} frames at {fps} FPS over {duration:g} s"
            )

    # Independently decode all video packets with FFmpeg and -xerror, catching
    # corrupt bitstreams even if the preceding FFprobe frame count completed.
    # Do not request -vsync / -fps_mode: some codec builds omit these options.
    video = run_command([
        "ffmpeg", "-hide_banner", "-nostdin", "-xerror", "-v", "error",
        "-i", str(media), "-map", "0:v:0", "-an", "-f", "null", "-",
    ], timeout=decode_timeout_seconds)
    if video.returncode:
        problems.append(f"FFmpeg could not decode video: {video.stderr.strip()[-400:]}")

    # Independently decode audio samples and prove that the encoded AAC is not
    # complete silence. -inf dBFS and missing volumedetect summaries both fail.
    audio = run_command([
        "ffmpeg", "-hide_banner", "-nostdin", "-xerror", "-v", "info",
        "-i", str(media), "-map", "0:a:0", "-vn",
        "-af", "volumedetect", "-f", "null", "-",
    ], timeout=decode_timeout_seconds)
    if audio.returncode:
        problems.append(f"FFmpeg could not decode audio: {audio.stderr.strip()[-400:]}")
    else:
        volume = mean_volume_dbfs(audio.stderr)
        if volume is None or not math.isfinite(volume) or volume < min_mean_dbfs:
            problems.append(
                f"decoded AAC is silent or too quiet: mean {volume} dBFS"
                f" (minimum {min_mean_dbfs} dBFS)"
            )
    if bt709_chart:
        problems.extend(verify_color_chart(media, width, height, decode_timeout_seconds))
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("media", type=Path, help="locally generated MP4 output")
    parser.add_argument("--fps", default="25", help="expected exact rational FPS")
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--height", type=int, default=360)
    parser.add_argument("--duration", type=float, default=2.0, help="seconds")
    parser.add_argument(
        "--expected-frames", type=int,
        help="require this exact decoded video frame count for a known export range",
    )
    parser.add_argument("--min-mean-dbfs", type=float, default=-60.0)
    parser.add_argument(
        "--decode-timeout-seconds", type=int, default=60,
        help=(
            "timeout for FFprobe frame counting and each full FFmpeg stream decode "
            "(60 for CI; up to 7200 for long physical exports)"
        ),
    )
    parser.add_argument("--color-profile", choices=COLOR_PROFILES,
                        help="require explicit matching FFprobe color tags")
    parser.add_argument("--bt709-chart", action="store_true",
                        help="also verify decoded first-frame calibration patch levels")
    args = parser.parse_args()
    if args.bt709_chart and (
        args.color_profile != "bt709-limited"
        or not chart_dimensions_supported(args.width, args.height)
    ):
        parser.error(
            "--bt709-chart requires --color-profile bt709-limited and supported dimensions"
        )
    fps = parse_rate(args.fps)
    if args.expected_frames is not None and args.expected_frames <= 0:
        parser.error("--expected-frames must be positive")
    if fps is None or args.width <= 0 or args.height <= 0 or (
        not math.isfinite(args.duration) or args.duration <= 0
    ) or not math.isfinite(args.min_mean_dbfs) or not 10 <= args.decode_timeout_seconds <= 7200:
        parser.error(
            "invalid expected FPS, dimensions, duration, audio threshold or decode timeout"
        )
    try:
        problems = verify(
            args.media, fps, args.width, args.height, args.duration, args.min_mean_dbfs,
            args.decode_timeout_seconds, color_profile=args.color_profile,
            bt709_chart=args.bt709_chart, expected_frames=args.expected_frames,
        )
    except RuntimeError as exc:
        problems = [str(exc)]
    if problems:
        for problem in problems:
            print(f"FAIL: {problem}", file=sys.stderr)
        return 1
    print(
        f"PASS: independent FFprobe/FFmpeg video and non-silent AAC decode: "
        f"{args.width}x{args.height} @ {fps} FPS"
    )
    if args.color_profile:
        mode = " and decoded calibration patch levels" if args.bt709_chart else ""
        print(f"PASS: {args.color_profile} color tags{mode}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
