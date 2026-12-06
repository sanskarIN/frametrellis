# SPDX-License-Identifier: GPL-3.0-or-later
"""Lossless FFmpeg WAV round trip with an independent analytic stereo oracle."""
import math
import pathlib
import struct
import subprocess
import sys
import tempfile


def run(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def pcm(rate, n):
    return b''.join(struct.pack('<ff', .5 * math.sin(2 * math.pi * 997 * i / rate),
                                .3 * math.cos(2 * math.pi * 1733 * i / rate)) for i in range(n))


def main(tool):
    in_rate, out_rate, frames = 48000, 44100, 48013
    expected_frames = (frames * out_rate + in_rate - 1) // in_rate
    with tempfile.TemporaryDirectory() as directory:
        root = pathlib.Path(directory)
        original, decoded, converted, wav, final = [root / name for name in
            ('original.f32', 'decoded.f32', 'converted.f32', 'out.wav', 'final.f32')]
        original.write_bytes(pcm(in_rate, frames))
        run('ffmpeg', '-v', 'error', '-y', '-f', 'f32le', '-ar', str(in_rate), '-ac', '2',
            '-i', str(original), '-c:a', 'pcm_f32le', str(wav))
        run('ffmpeg', '-v', 'error', '-y', '-i', str(wav), '-f', 'f32le', str(decoded))
        assert decoded.read_bytes() == original.read_bytes()
        with converted.open('wb') as output:
            run(tool, str(decoded), '2', str(in_rate), str(out_rate), stdout=output)
        run('ffmpeg', '-v', 'error', '-y', '-f', 'f32le', '-ar', str(out_rate), '-ac', '2',
            '-i', str(converted), '-c:a', 'pcm_f32le', str(wav))
        run('ffmpeg', '-v', 'error', '-y', '-i', str(wav), '-f', 'f32le', str(final))
        data = final.read_bytes()
        assert data == converted.read_bytes() and len(data) == expected_frames * 8
        actual = list(struct.iter_unpack('<ff', data))
        reference = list(struct.iter_unpack('<ff', pcm(out_rate, expected_frames)))
        rms = [math.sqrt(sum((actual[i][c] - reference[i][c]) ** 2
               for i in range(128, expected_frames - 128)) / (expected_frames - 256)) for c in (0, 1)]
        assert max(rms) < .0001, rms
        # Malformed partial stereo frame must be rejected, never reported as success.
        original.write_bytes(b'\0' * 7)
        failure = subprocess.run([tool, str(original), '2', str(in_rate), str(out_rate)], capture_output=True)
        assert failure.returncode != 0 and not failure.stdout
        print(f'WAV bit-exact round trips; {frames} -> {expected_frames} frames; independent stereo RMS errors {rms}')


if __name__ == '__main__':
    main(sys.argv[1])
