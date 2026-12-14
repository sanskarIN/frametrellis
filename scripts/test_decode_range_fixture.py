"""Focused, pure fixtures for the independent media decoder."""
import struct
import unittest

from decode_range_fixture import HEIGHT, WIDTH, audio_marker, decode_video_ids


def barcode(frame_id):
    raw = bytearray(WIDTH * HEIGHT * 3)
    for bit in range(6):
        intensity = 255 if frame_id & (1 << bit) else 0
        for y in range(53, 65):
            for x in range(9 + bit * 16, 20 + bit * 16):
                offset = (y * WIDTH + x) * 3
                raw[offset : offset + 3] = bytes((intensity,) * 3)
    return raw


class DecodeTests(unittest.TestCase):
    def test_video_sequence_and_repeated_frame(self):
        ids = (0, 13, 13, 63)
        self.assertEqual(decode_video_ids(b"".join(map(barcode, ids))), list(ids))

    def test_reject_truncated_and_ambiguous_frame(self):
        with self.assertRaisesRegex(ValueError, "RGB"):
            decode_video_ids(barcode(0)[:-1])
        frame = bytes((127,)) * (WIDTH * HEIGHT * 3)
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            decode_video_ids(frame)

    def test_stereo_marker_does_not_cancel_opposite_polarity(self):
        quiet = struct.pack("<hh", 0, 0)
        signal = struct.pack("<hh", 1000, -1000)
        audio = audio_marker(quiet * 96 + signal * 480 + quiet * 96)
        self.assertEqual(audio["decoded_samples_48k_stereo"], 672)
        self.assertEqual(audio["marker_window_start_sample"], 96)
        self.assertEqual(audio["marker_window_rms"], 1000)

    def test_reject_short_and_unaligned_audio(self):
        for raw in (b"", b"\x00" * 200, b"\x00" * 1921):
            with self.subTest(size=len(raw)), self.assertRaisesRegex(ValueError, "PCM"):
                audio_marker(raw)

