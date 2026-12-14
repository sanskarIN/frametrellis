"""Validate a decoded FrameTrellis range fixture (no Qt/MLT dependency)."""
import argparse
import json
import sys
from fractions import Fraction
from pathlib import Path

def integer(value):
    if type(value) is not int or value < 0:
        raise ValueError("expected a nonnegative integer")
    return value

def validate(decoded, expected):
    video, audio = decoded["video"], decoded["audio"]
    ids = list(map(integer, expected["ids"]))
    observed = list(map(integer, video["ids"]))
    if not ids or observed != ids or integer(video["count"]) != len(ids):
        raise ValueError("frame IDs or count do not match")
    fps = Fraction(expected["fps"])
    tolerance = Fraction(expected["pts_tolerance_seconds"])
    pts = list(map(Fraction, video["pts_seconds"]))
    if fps <= 0 or not 0 <= tolerance < 1 / (2 * fps):
        raise ValueError("invalid rate or timestamp tolerance")
    if (len(pts) != len(ids) or any(b <= a for a,b in zip(pts, pts[1:]))
            or any(abs(t - i / fps) > tolerance for i,t in enumerate(pts))):
        raise ValueError("video timestamps are not zero-based at the expected cadence")
    if audio["present"] is not True:
        raise ValueError("audio is missing")
    samples = integer(audio["decoded_samples_48k_stereo"])
    marker = integer(audio["marker_window_start_sample"])
    if abs(samples - integer(expected["samples"])) > integer(expected["samples_tolerance"]):
        raise ValueError("decoded sample count does not match")
    rms = Fraction(str(audio["marker_window_rms"]))
    minimum = Fraction(str(expected["minimum_marker_rms"]))
    if (minimum <= 0 or rms < minimum or marker >= samples
            or abs(marker - integer(expected["marker_sample"])) > integer(expected["marker_tolerance"])):
        raise ValueError("audio marker magnitude or offset does not match")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("decoded", type=Path)
    parser.add_argument("expected", type=Path)
    args = parser.parse_args()
    try:
        validate(*(json.loads(path.read_text(encoding="utf-8")) for path in (args.decoded, args.expected)))
    except (OSError, KeyError, TypeError, ValueError, ArithmeticError) as error:
        print(f"Range verification failed: {error}", file=sys.stderr)
        return 1
    print("Range evidence matches the fixture.")
    return 0

if __name__ == "__main__":
    sys.exit(main())
