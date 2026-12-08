# Independent export color calibration

The existing MP4 verifier can optionally check all four color declarations
reported by FFprobe: range, matrix, transfer and primaries. A missing or
`unknown` declaration does not prove a profile. Other exports keep the
existing video/audio checks unchanged.

```sh
python3 packaging/verify_export_media.py rendered.mp4 \
  --width 1920 --height 1080 --fps 25 --duration 2 \
  --color-profile bt709-limited
```

Other supported tag contracts are `bt709-full`, `bt2020-pq-limited` and
`bt2020-hlg-limited`. This checks their declared fields only, not correct
HDR rendering or independently matching container and codec metadata.

For a controlled, ungraded SDR synthetic fixture, also pass
`--bt709-chart`. Its first decoded frame must contain flat equal-area
tiles in two rows: black, white, red; green, blue, gamma-encoded gray.
The read checks the native eight-bit planar Y, Cb and Cr at the center of
each tile. It disables auto-rotation and automatic pixel-format conversion.
Absolute code errors are accumulated before averaging so opposite errors
cannot cancel. The accepted mean absolute error is at most four codes per
patch and plane. This is not a content inspection mode for ordinary footage.

The reference is [ITU-R BT.709-6, Tables 3–4](https://www.itu.int/dms_pubrec/itu-r/rec/bt/R-REC-BT.709-6-201506-I%21%21PDF-E.pdf).
For example, 100% red is (63, 102, 240), and legal-range black/white have
Y codes 16/235. The independent test builds Decimal expectations from the
primaries, creates local synthetic raw fixtures, and encodes H.264/AAC.
It rejects both correct tags with wrong sample levels and correct sample
levels with wrong tags.

```sh
python3 -m unittest discover -s packaging/tests -p test_verify_export_color.py -v
```

The real-codec case requires FFmpeg, FFprobe, libx264, and AAC encoding.
It does not attest to FrameTrellis's Qt/MLT rendering on any platform, and
the release workflows do not yet enable calibration on general exports.
