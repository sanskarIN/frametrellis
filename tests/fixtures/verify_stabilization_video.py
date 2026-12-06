# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproducible codec round-trip test for the experimental RGB stabilization CLI.

Requires Python 3 and FFmpeg with FFV1 support. No network or media assets needed.
Run: python tests/fixtures/verify_stabilization_video.py /path/to/frametrellis_stabilize_rgb
"""
import math
import pathlib
import random
import re
import statistics
import subprocess
import sys
import tempfile

W, H, N = 192, 144, 24
FRAME_BYTES = W * H * 3


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def make_clip():
    rng = random.Random(20261206)
    scenes = [bytes(rng.randrange(10, 120) for _ in range(W * H * 3)) for _ in range(2)]
    result = bytearray()
    for i in range(N):
        scene = i // 12
        dx = -4 if i % 2 == 0 else 4
        dy = 3 if i % 2 == 0 else -3
        base = bytearray(scenes[scene])
        # A uniquely bright fiducial permits independent motion measurement.
        for y in range(60, 80):
            for x in range(50 + scene * 70, 70 + scene * 70):
                p = 3 * (y * W + x)
                base[p:p + 3] = b'\xf0\xf0\xf0'
        frame = bytearray(FRAME_BYTES)
        for y in range(H):
            if not 0 <= y + dy < H:
                continue
            x0, x1 = max(0, -dx), min(W, W - dx)
            src = 3 * (y * W + x0)
            dst = 3 * ((y + dy) * W + x0 + dx)
            frame[dst:dst + 3 * (x1 - x0)] = base[src:src + 3 * (x1 - x0)]
        result.extend(frame)
    return bytes(result)


def make_fractional_clip():
    # Analytic continuous image and noninteger camera motion, never black at
    # source boundaries. Unlike make_clip, this has no intentional shot cut.
    result = bytearray()
    for i in range(N):
        dx, dy = ((-2.35, 1.65) if i % 2 == 0 else (2.35, -1.65))
        for y in range(H):
            for x in range(W):
                u, v = x - dx, y - dy
                texture = (78 + 16 * math.sin(0.38 * u + 0.11 * v)
                           + 15 * math.cos(0.16 * u - 0.43 * v)
                           + 13 * math.sin(0.49 * u - 0.29 * v)
                           + 10 * math.cos(0.31 * u + 0.51 * v))
                marker = 185 * math.exp(-((u - 87) ** 2 + (v - 69) ** 2) / 55)
                value = min(255, round(texture + marker))
                result.extend((value, value, value))
    return bytes(result)


def centroids(raw):
    assert len(raw) == N * FRAME_BYTES
    result = []
    for i in range(N):
        frame = raw[i * FRAME_BYTES:(i + 1) * FRAME_BYTES]
        points = [(p % W, p // W) for p in range(W * H)
                  if min(frame[3 * p:3 * p + 3]) > 200]
        assert points, 'fiducial missing'
        result.append(tuple(sum(p[c] for p in points) / len(points) for c in range(2)))
    return result


def jitter(raw):
    points = centroids(raw)
    # Measure within each shot, not across the deliberate hard cut.
    return sum(statistics.pstdev([p[c] for p in points[s:s + 12]]) ** 2
               for s in (0, 12) for c in (0, 1)) ** 0.5


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    executable = str(pathlib.Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='ft-stabilization-') as tmp:
        d = pathlib.Path(tmp)
        raw, encoded, decoded, output, final, roundtrip = [d / x for x in (
            'source.rgb', 'source.mkv', 'decoded.rgb', 'stabilized.rgb', 'stabilized.mkv', 'roundtrip.rgb')]
        raw.write_bytes(make_clip())
        ff = ['ffmpeg', '-hide_banner', '-loglevel', 'error', '-nostdin', '-y']
        def encode(source, destination):
            run(*ff, '-f', 'rawvideo', '-pixel_format', 'rgb24', '-video_size', f'{W}x{H}',
                '-framerate', '24', '-i', str(source), '-c:v', 'ffv1', '-pix_fmt', 'bgr0', str(destination))
        def decode(source, destination):
            run(*ff, '-i', str(source), '-f', 'rawvideo', '-pix_fmt', 'rgb24', str(destination))
        encode(raw, encoded)
        decode(encoded, decoded)
        assert decoded.read_bytes() == raw.read_bytes(), 'input codec not lossless'
        with output.open('wb') as out:
            r = run(executable, str(decoded), str(W), str(H), '3', '4', stdout=out, stderr=subprocess.PIPE)
        diagnostics = r.stderr.decode('utf-8')
        assert re.search(r'frames=24 discontinuities=1\b', diagnostics), diagnostics
        encode(output, final)
        decode(final, roundtrip)
        assert roundtrip.read_bytes() == output.read_bytes(), 'output codec not lossless'
        before, after = jitter(decoded.read_bytes()), jitter(roundtrip.read_bytes())
        assert after < before * 0.35, (before, after)
        print(diagnostics.strip())
        print(f'Fiducial jitter (pooled within-shot std dev): {before:.6f} -> {after:.6f} pixels')
        print(f'Reduction: {100 * (1 - after / before):.2f}%')
        print('Two FFV1 lossless round trips and hard-cut detection passed.')
        # Exercise the new fractional and crop path on continuous-texture footage.
        raw.write_bytes(make_fractional_clip())
        encode(raw, encoded)
        decode(encoded, decoded)
        assert decoded.read_bytes() == raw.read_bytes()
        with output.open('wb') as out:
            r = run(executable, str(decoded), str(W), str(H), '3', '4', '--subpixel', '--crop',
                    stdout=out, stderr=subprocess.PIPE)
        diagnostics = r.stderr.decode('utf-8')
        assert re.search(r'frames=24 discontinuities=0\b', diagnostics), diagnostics
        zoom = float(re.search(r'crop_zoom=([0-9.]+)', diagnostics).group(1))
        assert 1 < zoom <= 2
        encode(output, final)
        decode(final, roundtrip)
        stabilized = roundtrip.read_bytes()
        assert stabilized == output.read_bytes()
        assert min(stabilized) > 0, 'crop exposed black pixels'
        before, after = jitter(decoded.read_bytes()), jitter(stabilized)
        assert after < before * 0.40, (before, after)
        print(diagnostics.strip())
        print(f'Fractional-motion jitter: {before:.6f} -> {after:.6f} pixels; no exposed black pixels')
        # Reject partial frames without emitting output.
        raw.write_bytes(b'\0')
        bad = subprocess.run([executable, str(raw), str(W), str(H), '3', '1'], capture_output=True)
        assert bad.returncode != 0 and not bad.stdout
        print('Malformed raw input rejection passed.')


if __name__ == '__main__':
    main()
