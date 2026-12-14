import copy
import unittest
from validate_range_evidence import validate

class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.expected = dict(ids=[1, 2, 2], fps="30", pts_tolerance_seconds=".001",
                             samples=4800, samples_tolerance=1, marker_sample=100,
                             marker_tolerance=2, minimum_marker_rms=10)
        self.decoded = dict(video=dict(ids=[1, 2, 2], count=3, pts_seconds=["0", ".033333", ".066667"]),
                            audio=dict(present=True, decoded_samples_48k_stereo=4801,
                                       marker_window_start_sample=102, marker_window_rms=800))

    def test_tolerance_and_repeat_frame(self):
        validate(self.decoded, self.expected)

    def test_bad_evidence(self):
        cases = [("video", "ids", [2, 2, 3]), ("video", "count", 2),
                 ("video", "pts_seconds", ["0", "0", ".066667"]),
                 ("video", "pts_seconds", [".033333", ".066667", ".1"]),
                 ("video", "pts_seconds", ["0", ".025", ".066667"]),
                 ("audio", "present", False), ("audio", "marker_window_rms", 0),
                 ("audio", "marker_window_start_sample", 103),
                 ("audio", "decoded_samples_48k_stereo", 5000)]
        for section, key, value in cases:
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                evidence = copy.deepcopy(self.decoded)
                evidence[section][key] = value
                validate(evidence, self.expected)
