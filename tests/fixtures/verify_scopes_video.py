# SPDX-License-Identifier: GPL-3.0-or-later
"""Lossless FFV1 test of scope diagnostic, compared against an independent RGB reference."""
import json
import pathlib
import random
import subprocess
import sys
import tempfile


def run(*args):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout


def verify(tool):
    w, h = 64, 32
    rng = random.Random(67)
    raw = bytes(rng.randrange(256) for _ in range(w * h * 3))
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        original, video, decoded = (root / n for n in ('original.rgb', 'fixture.mkv', 'decoded.rgb'))
        original.write_bytes(raw)
        run('ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{w}x{h}',
            '-r', '1', '-i', str(original), '-c:v', 'ffv1', '-pix_fmt', 'bgr0', str(video))
        run('ffmpeg', '-v', 'error', '-i', str(video), '-f', 'rawvideo', '-pix_fmt', 'rgb24', str(decoded))
        assert decoded.read_bytes() == raw
        actual = json.loads(run(tool, str(decoded), str(w), str(h)))
        expected = {'samples': w*h, 'histogram': [[0]*256 for _ in range(4)],
                    'waveform': [0]*(16*256), 'parade': [[0]*(16*256) for _ in range(3)],
                    'vectorscope': [0]*(32*32)}
        def quantize(v, n):
            return int(max(0, min(1, v))*(n-1)+0.5)
        for i in range(w*h):
            r, g, b = raw[3*i:3*i+3]
            y = (0.2126*r+0.7152*g+0.0722*b)/255
            col = (i % w)*16//w
            for c, v in enumerate((r, g, b)):
                expected['histogram'][c][v] += 1
                expected['parade'][c][col*256+v] += 1
            level = quantize(y, 256)
            expected['histogram'][3][level] += 1
            expected['waveform'][col*256+level] += 1
            cb = quantize((b/255-y)/1.8556+0.5, 32)
            cr = quantize((r/255-y)/1.5748+0.5, 32)
            expected['vectorscope'][cr*32+cb] += 1
        assert actual == expected
        decoded.write_bytes(raw[:-1])
        assert subprocess.run([tool, str(decoded), str(w), str(h)], capture_output=True).returncode != 0
        print(f'{w*h} FFV1-decoded pixels: all histogram, waveform, parade and vectorscope bins match; truncated input rejected')


if __name__ == '__main__':
    verify(str(pathlib.Path(sys.argv[1]).resolve()))
