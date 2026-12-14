"""Decode a short FrameTrellis barcode fixture for validate_range_evidence.py."""

import argparse
import json
import math
import struct
import subprocess
import sys
from pathlib import Path

WIDTH, HEIGHT = 160, 90
RGB_STRIDE = WIDTH * HEIGHT * 3
MAX_FRAMES = 240
SAMPLE_RATE = 48_000
MAX_SAMPLES = SAMPLE_RATE * 12
WINDOW = SAMPLE_RATE // 100
STEP = SAMPLE_RATE // 1_000
MAX_INPUT_BYTES = 16 * 1024 * 1024


def invoke(tool, *arguments):
    """Use argv directly and never allow stdin, network, or unbounded run time."""
    process = subprocess.run(
        (tool, "-v", "error", "-protocol_whitelist", "file,pipe", *arguments),
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
        timeout=30,
    )
    if process.returncode:
        error = process.stderr.decode("utf-8", "replace").strip()
        raise ValueError(f"{tool} failed: {error[:240] or process.returncode}")
    return process.stdout


def decode_video_ids(raw):
    """Decode the six cells of the lower-left barcode or reject ambiguous cells."""
    frames, remainder = divmod(len(raw), RGB_STRIDE)
    if remainder or not 0 < frames <= MAX_FRAMES:
        raise ValueError("invalid or oversized RGB frame sequence")
    pixels = memoryview(raw)
    offsets = [
        [(y * WIDTH + x) * 3 for y in range(53, 65, 3) for x in range(9 + bit * 16,
                                                                      20 + bit * 16, 3)]
        for bit in range(6)
    ]
    ids = []
    for base in range(0, len(raw), RGB_STRIDE):
        frame_id = 0
        for bit, cell in enumerate(offsets):
            total = sum(sum(pixels[base + index : base + index + 3]) for index in cell)
            level = total / (3 * len(cell))
            if 96 < level < 160:
                raise ValueError(f"ambiguous barcode cell {bit} at frame {len(ids)}")
            if level >= 160:
                frame_id |= 1 << bit
        ids.append(frame_id)
    return ids


def audio_marker(raw):
    """Report total stereo samples and the first strongest 10 ms RMS window."""
    count, remainder = divmod(len(raw), 4)
    if remainder or not WINDOW <= count <= MAX_SAMPLES:
        raise ValueError("invalid or oversized stereo PCM sequence")
    block_energy = []
    energy = 0
    for index, (left, right) in enumerate(struct.iter_unpack("<hh", raw), start=1):
        energy += left * left + right * right
        if index % STEP == 0:
            block_energy.append(energy)
            energy = 0
    blocks_per_window = WINDOW // STEP
    peak = running = sum(block_energy[:blocks_per_window])
    start = 0
    for index in range(blocks_per_window, len(block_energy)):
        running += block_energy[index] - block_energy[index - blocks_per_window]
        if running > peak:
            peak = running
            start = (index - blocks_per_window + 1) * STEP
    return {
        "present": True,
        "decoded_samples_48k_stereo": count,
        "marker_window_start_sample": start,
        "marker_window_rms": math.sqrt(peak / (2 * WINDOW)),
    }


def decode(path):
    local = Path(path).resolve(strict=True)
    if not local.is_file() or not 0 < local.stat().st_size <= MAX_INPUT_BYTES:
        raise ValueError("provide a nonempty local fixture of at most 16 MiB")
    pts_payload = invoke(
        "ffprobe",
        "-select_streams", "v:0", "-read_intervals", f"%+#{2 * MAX_FRAMES + 1}",
        "-show_entries", "frame=best_effort_timestamp_time", "-of", "json", str(local),
    )
    pts = [frame["best_effort_timestamp_time"] for frame in json.loads(pts_payload)["frames"]]
    raw_video = invoke(
        "ffmpeg", "-nostdin", "-threads", "1", "-i", str(local), "-map", "0:v:0",
        "-vf", f"scale={WIDTH}:{HEIGHT}:flags=neighbor", "-pix_fmt", "rgb24",
        "-fps_mode", "passthrough", "-frames:v", str(MAX_FRAMES + 1), "-f", "rawvideo", "-",
    )
    ids = decode_video_ids(raw_video)
    if len(pts) != len(ids):
        raise ValueError("timestamp and decoded-frame counts do not match")
    raw_audio = invoke(
        "ffmpeg", "-nostdin", "-threads", "1", "-i", str(local), "-map", "0:a:0",
        "-af", f"aresample={SAMPLE_RATE},atrim=end_sample={MAX_SAMPLES + 1}",
        "-ac", "2", "-ar", str(SAMPLE_RATE), "-f", "s16le", "-",
    )
    return {
        "video": {"ids": ids, "count": len(ids), "pts_seconds": pts},
        "audio": audio_marker(raw_audio),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", type=Path)
    parser.add_argument("--output", type=Path, help="Write a new UTF-8 JSON file")
    args = parser.parse_args()
    try:
        result = json.dumps(decode(args.fixture), indent=2) + "\n"
        if args.output:
            with args.output.open("x", encoding="utf-8") as output:
                output.write(result)
        else:
            print(result, end="")
    except (OSError, ValueError, KeyError, TypeError, subprocess.TimeoutExpired) as error:
        print(f"Fixture decode failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

