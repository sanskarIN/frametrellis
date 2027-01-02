# Export regression matrix

This document defines repeatable acceptance checks for FrameTrellis MP4 export. It is a test plan, not a claim that the cases have passed.

| Case | Setup | Expected result |
| --- | --- | --- |
| Short video | Single short video clip | Valid MP4 with expected picture duration |
| Audio retention | Video and separate audio track | Audible AAC output and expected duration; missing/wrong audio stream fails verification before publication |
| Video-only output | Disable audio in Export dialog | No audio stream in the resulting MP4; an unexpected stream fails verification before publication |
| Quick profile | Supported source and Quick preset | Valid H.264/AAC output |
| Turbo preview | Supported source and Turbo preset | Valid preview-size output |
| No-upscale | Small source and no-upscale enabled | Output does not exceed permitted source dimensions |
| Custom output width (v1.5 candidate) | Choose even custom width at nondefault rational output FPS | Exact requested width, even aspect-ratio-derived height, correct AAC/FPS/duration and unchanged project; invalid width rejects before publication |
| Custom width with no-upscale | Request a width larger than project with no-upscale enabled | Keep the source canvas dimensions; batch variants retain their own preset resolutions |
| Cancellation | Cancel a long render | Previous destination remains intact |
| Failed encoder | Simulate a render-helper failure | Failure is reported and destination is not replaced |
| Destination collision | Existing output file | Replace only after a fully verified render |
| Missing media | Project with offline source | Clear failure or documented placeholder behavior; no silent success |
| Non-ASCII paths | Unicode project and output paths | Output is created and playable |
| Clean Windows packaged FPS matrix | On each clean Windows 2022/2025/11 ARM host, use only its portable renderer and generated 2-second self-test .ftproj | Six separate MP4 exports at Match/24/25/30000/1001/30/60 FPS, custom even output width 320, independent nonempty ISO BMFF ftyp headers and no external development DLLs |
| Packaged CLI no-overwrite | Retry the first finished MP4 with --refuse-existing-output | Nonzero renderer exit and exactly unchanged SHA256 checksum |
| Clean-host GUI repeated startup | Launch the packaged GUI using the default backend independently 3 times on native x64 hosts and 5 on ARM x64 emulation | Every startup stays alive until screenshot, loads only packaged/Windows DLLs and exits cleanly; a subsequent success never hides a failure |

**Packaged Windows evidence:** `.github/workflows/package-windows.yml` invokes
`packaging/windows/verify.ps1` against the ZIP and installer without developer
tools on `PATH`. The portable renderer uses disposable synthetic footage and
exports **six separate MP4s** at Match, 24, 25, 30000/1001,
30 and 60 FPS at custom even width 320. The clean-host verifier checks
the ISO BMFF MP4 `ftyp` header for every output and confirms that
`--refuse-existing-output` preserves an already finished file byte-for-byte.
The GUI is also launched independently three times on Windows 2022 and 2025
and five times on Windows 11 ARM, retaining individual screenshots, logs and
exit statuses. A nonempty file alone is **not proof of full stream integrity
or audible output**; real media-player and probe validation remains mandatory
before stable v1.5.0.

## Execution protocol

1. Generate disposable fixtures; do not commit copyrighted sample media.
2. Run unit, integration and GUI suites on supported CI platforms.
3. Probe the resulting media streams and duration independently of the editor.
4. Verify cancellation and failure cleanup, including temporary files.
5. Record OS, compiler, Qt, MLT, FFmpeg versions, preset, fixture details and command output.
6. File reproducible issues for failures. Do not treat this matrix as proof of automated coverage until corresponding tests exist.

## Implemented regression case (v1.3 development)

`tests/integration/tst_render.cpp::unicodeExportPathProducesPlayableMedia` now exercises an MP4 export to a Unicode-named directory and filename, probes the video and audio streams, and verifies temporary-part cleanup. The case must still pass on CI before it can be considered verified; this does not cover all internationalized filesystem configurations.


## Independent MP4/MP3 stream verification (v1.5 development)

\`packaging/verify_export_media.py\` is a second-implementation gate that
inspects an **actual freshly encoded MP4** with FFprobe, independently decodes
its video and AAC using FFmpeg, and checks that the decoded AAC has a measurable
mean volume above the configured floor. It rejects missing/wrong streams,
incorrect exact rational frame rate, width/height, unusual codecs, unexpected
container duration, malformed metadata, corrupt decode and silent audio.
It never accesses personal footage or a remote URL. The smoke fixture is the
two-second synthetic project generated by \`frametrellis-render --self-test\`.

On machines with FFmpeg/FFprobe on PATH, run:

\`\`\`bash
python3 packaging/verify_export_media.py /path/to/self-test-export.mp4 \
  --fps 25 --width 640 --height 360 --duration 2
\`\`\`

For frame-accurate delivery checks, pass the known decoded frame count with
`--expected-frames`. A one-frame export at 25 FPS uses
`--fps 25 --duration 0.04 --expected-frames 1`. With only an expected
duration, the verifier allows a two-frame tolerance for container and encoder
rounding. The Windows package build uses exact counts to check a converted
range and a one-frame cut, including H.264 picture and non-silent AAC audio.

The native Linux and both native Mac CI jobs run this independent check after
generating the sample project, as does the Windows package-building CI job.
All three operating-system build paths also render the disposable project a
second time with `--fps 30000/1001 --width 320` and independently verify the
resulting **320x180**, rational-FPS MP4 and non-silent AAC audio. This is an
executable gate for export-FPS conversion, not a source-code-only check.
The Windows package-build CI independently FFprobes and fully decodes all
six output frame-rate cases and verifies non-silent AAC at each rate; the
clean Windows verifier checks real packaged-binary exports **without**
requiring a developer FFmpeg tool on its PATH.
A separate Windows package-build gate stretches the disposable three-lane
picture/overlay/audio timeline into approximately one minute, renders it at
30000/1001 FPS and independently verifies MP4/AAC decoding, exact frame rate
and a stricter two-percent duration tolerance (minimum 200 ms). The
experimental Linux AppImage and read-only mounted macOS DMGs are likewise
tested using independent FFprobe/FFmpeg analysis of **bundled helper**
exports. These passes do **not** prove long exports with real user footage,
physical speaker audibility, color fidelity, all delivery presets, signing
or hardware GPU/driver stability; those remain distinct v1.5.0 gates.

## Opt-in Windows resource samples (v1.5 development)

The packaged-renderer harness can optionally record **peak working-set** and
**peak private-memory** bytes per repeated export. For example, in an ordinary
PowerShell terminal, invoke `scripts/windows/Test-FrameTrellisRepeatedExports.ps1`
with `-Renderer <installed-frametrellis-render.exe>`,
`-OutputDirectory <new-local-test-folder>`, `-Project <copy-of-project.ftproj>`,
`-Runs 3`, `-SampleResources` and `-SampleIntervalMs 500`.

This mode polls **only the child renderer started by the harness**. It does not
inspect the editor or other processes and does not change any existing media.
The local JSON summary adds `resourceSamples`, `peakWorkingSetBytes` and
`peakPrivateBytes` per run, with null memory values when no sample was
obtained. The flag is **off by default**; without it, the original timeout
and output-integrity behavior remains unchanged. Peak memory is a sampled
observation, not a precise allocation trace, and cannot establish the native
root cause of crashes #175/#185. Use Windows Event Viewer and private WER
call stacks where appropriate.

Output directories, input project paths, stdout/stderr and JSON summaries can
contain private filesystem details. Nothing is uploaded automatically. Review
and redact files before sharing; never publish crash dumps with private media.
The disposable Windows fixture checks both default-off and enabled sampling,
along with output-missing/empty/nonempty classifications.

## Extended multi-track stress export (v1.5 development)

The Windows package-build CI also uses
`packaging/make_export_stress_fixture.py` to extend **only** its disposable
FrameTrellis self-test project into approximately one minute of back-to-back
picture, overlay and audio clips. When the source self-test has its generated
burn-in subtitle, its cue is repeated at the same offset in each clip period
(including the last), so the long sequence keeps exercising the subtitle
compositor. The original self-test package still verifies actual subtitle
pixels in its short export; the long verifier does not inspect caption pixels.
The original self-test source media are unchanged and no private material is
accessed. A fresh rendering subprocess
exports that multi-track sequence at 30000/1001 FPS. Independent FFprobe/FFmpeg
checks exact rational FPS, MP4 video/AAC stream presence, complete picture
decode, non-silent sound and duration with a tightened **2%** tolerance
(minimum 200 ms), rather than silently accepting a missing final 10%.
This test covers more timeline iterations than the existing 2-second smoke,
but does **not** establish that the native Windows #175 faults are resolved.

## Future automation priorities

- Add generated-media integration tests for Unicode paths and destination replacement.
- Add fault-injection coverage for encoder failure and cancellation races.
- Track render speed on consistent hardware without making brittle absolute performance assertions.
