# Guided media relink review

FrameTrellis offers two distinct ways to reconnect missing source files. The
existing **Relink Missing Media from Folder** action deliberately ignores
ambiguous filename matches and applies uniquely probed sources in one undoable
edit. **Review Missing Media Candidates** is a separate, manual workflow for
projects whose sources have moved, been renamed, or appear more than once.

## Review and relink

1. Open a project with offline source media, then choose **Edit → Review
   Missing Media Candidates**. The editor pauses playback.
2. Choose a readable search folder. FrameTrellis walks the folder without
   following symbolic links and uses the existing 500-file / 10,000-entry
   discovery limits.
3. Expand a source row to inspect its proposed replacements. Matching uses
   case-insensitive filename and stem, original byte size, modification time,
   extension and containing folder. Scores rank suggestions; they do **not**
   prove that two files contain identical media.
4. The scanner probes at most 256 candidate sources with MLT/FFmpeg. It checks
   source type and whether current timeline clips could still be valid.
   Changed codecs, source duration, video size, audio channels and native frame
   rate appear as warnings.
5. Select **Relink** on the exact candidate you want, inspect the confirmation
   and approve it. FrameTrellis rechecks the source on the main thread and uses
   the existing undoable media-replacement command. Every selection is a
   separate **Undo** step.
6. If discovery completed without truncation, **Apply unique matches** can
   apply rows with exactly one compatible nonshared candidate. Ambiguous,
   repeated-source and incomplete matches are not applied automatically.

## Safety and limitations

- The review cannot copy, move, modify or delete original source media.
- It never changes the project until a replacement is explicitly confirmed.
- It does not guarantee that two similarly named files have identical video
  frames or sound. Inspect the recovered timeline and export result.
- A source may change between a scan and selection; application checks file
  path identity, byte count, timestamp, codec probe, and timeline invariants.
- Scanning is bounded and cancellation-aware. A long-running disk traversal
  may take a moment to reach a cancellation checkpoint.
- Truncated scans cannot establish global filename uniqueness. Choose a
  smaller folder or review the matching files manually.
- Replacing a project while a scan runs discards its results so stale
  background work cannot relink the new project.
- A missing source whose name no longer resembles the previous filename may
  not be proposed. Select it directly using the existing per-asset **Relink**
  action from the Media Bin.
- File paths and metadata are local to the project. Never share reports with
  source paths enabled unless you intend to disclose the locations.

## Exporting a review

**Copy summary** places path-free text on the clipboard. **Export JSON**
preserves all review rows and their independent evidence. **Export CSV**
produces spreadsheet-safe quoted fields; leading formula characters are
escaped. Both exports omit local media paths by default. You may explicitly
enable path inclusion before exporting.

Reports require a new filename and never overwrite existing files, including
the current project or any imported media file. They contain metadata only,
not the media bytes and not a replacement project file.

## Diagnosing an incomplete review

- **No compatible candidates:** confirm the folder and source filename or use
  per-asset relink with a known replacement path.
- **Ambiguous:** inspect all candidate paths and source metadata; no guess is
  automatically applied.
- **Probe failure:** inspect the source in a player or check whether MLT/FFmpeg
  supports its codec, then retry.
- **Incompatible timeline:** the candidate may be too short, missing the
  required audio/video stream, or have invalid source metadata. Relinking is
  rejected rather than corrupting the existing edit.
- **Scan incomplete:** try the nearest directory rather than scanning an
  entire drive. Large source trees have conservative entry and probe limits.
