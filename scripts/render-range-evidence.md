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

To unpack a known short barcode media fixture directly (rather than writing a
decoded JSON report by hand), use FFmpeg and FFprobe:

    python scripts/decode_range_fixture.py reference.mkv --output decoded.json
    python scripts/validate_range_evidence.py decoded.json expected.json

The decoder is for trusted, local QA media: up to 16 MiB input, 240 decoded video
frames, and 12 seconds of decoded audio. It assumes the native-range fixture's
160x90, six-bit grayscale barcode and reports presentation timestamps from
FFprobe without rebasing or sorting them. Ordinary export files do not have that
barcode. The marker index is the first strongest 10 ms RMS window on a 1 ms
grid and is not the first nonzero sample. Derive its expected index and tolerance
from the fixture's burst envelope, sample rate and grid. For example, a burst
starting at sample 16016 with a 96-sample linear attack first has a full-strength
window at sample 16128 on the 48-sample grid.

Generate expectations independently; this command supplies observations only.
Running this on a reference mux validates the fixture and the tools, not the
native FrameTrellis renderer. Keep the patched renderer unqualified until it
passes an actual Qt/MLT export with this evidence.
