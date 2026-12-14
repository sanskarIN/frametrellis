# Verify decoded render-range evidence

Run `python scripts/validate_range_evidence.py decoded.json expected.json`
after independently decoding a known barcode-and-audio-marker fixture. This
checks a report, not a media file; it neither builds nor executes FrameTrellis.
The decoder should provide `video.ids`, `video.count`, `video.pts_seconds`,
and `audio.present`, `audio.decoded_samples_48k_stereo`,
`audio.marker_window_start_sample`, and `audio.marker_window_rms`.

Example expectation (adapt from fixture design, not candidate output):

```json
{"ids":[1,2,2],"fps":"30","pts_tolerance_seconds":"0.001",
 "samples":4800,"samples_tolerance":1,"marker_sample":100,
 "marker_tolerance":2,"minimum_marker_rms":10}
```

Explicitly justify tolerances for container timestamps, audio padding and
decoder marker resolution. The frame ID sequence can include duplicates.
The validator expects zero-based PTS and PCM decoded at 48 kHz stereo.

Run the synthetic checks with
`python -m unittest discover -s scripts -p test_validate_range_evidence.py`.
