# Windows package crash evidence

The Windows package verifier still treats every required GUI launch independently.
Neither repeated launches nor diagnostic graphics/audio variants can erase a
default-backend failure. Issue [#185](https://github.com/sanskarIN/frametrellis/issues/185)
records the intermittent packaged x64 GUI crash under Windows 11 ARM emulation.
This evidence collection does not diagnose or fix the native crash.

A timed-out or nonzero-exit launch now records an
`editor-<matrix-os>-<launch>.crash.json` artifact. On a nonzero exit, the report
keeps the signed exit code and matching eight-digit hex code
(e.g. `-1073741819` and `0xc0000005`). A Windows Application Error Event 1000
is attributed to that launch only when its XML records the same faulting
process ID, process creation FILETIME, and executable path, and the event
timestamp is within the observed window. The collector polls at most four
times, with at most seven seconds of requested delay; missing, uncorrelatable
or inaccessible event records are kept distinct from a matched event.

Artifacts contain only the launch result, timestamp/ID and, for a matching
event, validated exception code, module basename and fault offset. The
collector never exports the raw event, executable path, computer name,
profile application logs, or crash dumps. This is fault location evidence,
not a native stack. Module and offset may be null when Windows did not
provide acceptable values. The existing dedicated synthetic project
stdout/stderr, screenshots, and smoke checkpoints are unchanged.

Run the pure fixture regression with:

```sh
pwsh -NoProfile -File packaging/tests/test_launch_crash_evidence.ps1
```

On a real Windows ARM hosted run, inspect the per-launch artifact if a
failure occurs and retain the original strict failure. A series of green
runs is additional non-reproduction only. Physical native x64 repetition
and a cause-specific regression remain separate gates.
