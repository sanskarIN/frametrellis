#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run the same app/controller test on two same-runner native builds.
set -euo pipefail
if [[ $# != 2 ]]; then
  echo "Usage: $0 <baseline build directory> <candidate build directory>" >&2
  exit 64
fi
evidence="$RUNNER_TEMP/edited-sequence-pair"
mkdir -p "$evidence"
export QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software SDL_AUDIODRIVER=dummy
export QT_LOGGING_RULES='ft.*.info=false' QT_FORCE_STDERR_LOGGING=1
unset FT_DEMO_MEDIA FT_SCREENSHOT_DIR
find_gui() {
  ctest --test-dir "$1" --show-only=json-v1 |
    python3 -c 'import json,sys; print(next(t["command"][0] for t in json.load(sys.stdin)["tests"] if t["name"]=="tst_gui"))'
}
baseline=$(find_gui "$1")
candidate=$(find_gui "$2")
[[ -x "$baseline" && -x "$candidate" && "$baseline" != "$candidate" ]]
for run in 0 1 2 3; do
  if (( run % 2 == 0 )); then order=(baseline candidate); else order=(candidate baseline); fi
  for lane in "${order[@]}"; do
    "${!lane}" editedProjectPreviewAndRangedExport >"$evidence/$run-$lane.log" 2>&1
    grep -q 'PASS.*editedProjectPreviewAndRangedExport' "$evidence/$run-$lane.log"
  done
done
python3 - "$evidence" <<'PY'
import json
import pathlib
import statistics
import sys

evidence = pathlib.Path(sys.argv[1])
samples = {lane: [] for lane in ("baseline", "candidate")}
digests = set()
for n in range(4):
    for lane in samples:
        log = (evidence / f"{n}-{lane}.log").read_text(encoding="utf-8")
        rows = [
            json.loads(line.split("FT_EDITED_PROJECT_SEEK ", 1)[1])
            for line in log.splitlines()
            if "FT_EDITED_PROJECT_SEEK " in line
        ]
        assert len(rows) == 1, (n, lane, len(rows))
        row = rows[0]
        assert row["sourceWidth"] == 1920 and row["sourceHeight"] == 1080
        raw = row["sampleNanoseconds"]
        assert len(raw) == 32 and all(x > 0 for x in raw)
        digest = row["sourceSha256"]
        assert len(digest) == 64
        digests.add(digest)
        if n:
            samples[lane].append(row)
assert len(digests) == 1, ("source inputs were not byte-identical", sorted(digests))
summary = {
    "method": "one discarded outer pair, three measured pairs, alternating order",
    "sourceSha256": digests.pop(),
    "measurements": samples,
    "medianOfRunMedianMs": {k: statistics.median(j["medianMs"] for j in v) for k, v in samples.items()},
    "medianOfRunP95Ms": {k: statistics.median(j["p95Ms"] for j in v) for k, v in samples.items()},
}
(evidence / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
print(json.dumps({k: v for k, v in summary.items() if k != "measurements"}, indent=2))
PY