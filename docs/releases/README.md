# Release notes

Release notes for each tagged version live in this folder (`vX.Y.Z.md`) and are used as the
GitHub release description. Unreleased changes are collected in [unreleased.md](unreleased.md).

## Next featured release — preparation only

**v1.6.0 targets December 1, 2026**, subject to qualification and a separate
owner publication decision. See the [featured notes](v1.6.0.md),
[preflight](v1.6.0-preflight.md) and
[owner runbook](v1.6.0-owner-release-runbook.md).

## Latest published stable release

**[FrameTrellis v1.5.4](https://github.com/sanskarIN/frametrellis/releases/tag/v1.5.4)**
was published on **28 November 2026** with all five Windows x64 assets.
Linux and macOS remain source builds. Do not modify the existing tag or assets.

| Version | Notes |
|---|---|
| 1.6.0 | [v1.6.0.md](v1.6.0.md) — featured candidate, target 1 December 2026 |
| 1.5.4 | [v1.5.4.md](v1.5.4.md) — published stable 28 November 2026 |
| 1.5.3 | [v1.5.3.md](v1.5.3.md) — published stable 26 November 2026 |
| 1.5.2 | [v1.5.2.md](v1.5.2.md) — published stable 24 November 2026 |
| 1.5.1 | [v1.5.1.md](v1.5.1.md) — published stable 20 November 2026 |
| 1.5.0 | [v1.5.0.md](v1.5.0.md) — published featured stable 16 November 2026 |
| 1.4.0 | [v1.4.0.md](v1.4.0.md) — published stable 2 November 2026 |
| 1.3.1 | [v1.3.1.md](v1.3.1.md) — maintenance corrections |
| 1.3.0 | [v1.3.0.md](v1.3.0.md) — media bin, timecode and render diagnostics |
| 1.2.2 | [v1.2.2.md](v1.2.2.md) — MP4 presets and resolution validation |
| 1.2.1 | [v1.2.1.md](v1.2.1.md) — Windows packaging verification |
| 1.2.0 | [v1.2.0.md](v1.2.0.md) — multi-clip editing and batch adjustments |
| 1.1.1 | [v1.1.1.md](v1.1.1.md) — title creation guard |
| 1.1.0 | [v1.1.0.md](v1.1.0.md) — title overlays and container renderer |
| 1.0.0 | [v1.0.0.md](v1.0.0.md) — first stable release |

The earlier stable [v1.4.0 GitHub release](https://github.com/sanskarIN/frametrellis/releases/tag/v1.4.0)
was published on **2 November 2026** from commit
[`1ba161ed`](https://github.com/sanskarIN/frametrellis/commit/1ba161ed8b7d7f8a0a38494e535e3ac8644d797f).
Its Windows installer, portable ZIP, SPDX bill of materials, corresponding
source archive and SHA-256 checksums are attached. The exact release commit
passed [main CI](https://github.com/sanskarIN/frametrellis/actions/runs/41466264193),
[Windows packages](https://github.com/sanskarIN/frametrellis/actions/runs/41466264022)
and [release-asset attachment](https://github.com/sanskarIN/frametrellis/actions/runs/41470759563).
These automated results do **not** establish physical-device QA.
The older [v1.3.1 release](https://github.com/sanskarIN/frametrellis/releases/tag/v1.3.1)
remains available for projects that do not need v1.4 functionality.
The [v1.3.0 verification report](v1.3.0-verification.md) documents
that earlier release's automated/manual testing distinction.

## Publishing a release as the repository owner

For v1.4.0 and subsequent releases, consult the
[manual release checklist](manual-publication.md) and the release-specific
runbook. The repository owner publishes releases through the GitHub UI;
preparation workflows must not create a GitHub tag or publish a release.
Attachment workflows depend on the version and its separately approved
distribution scope. Verify each release's actual published asset list and
checksums rather than assuming every workflow will upload files.

The `Windows packages` CI workflow runs independently of publication.
Website downloads must point to the actual published artifacts. Release
publication and unpublication are manual owner decisions; the
[v1.5.0 publication audit](../development/release-publication-policy.md)
is **read-only** and cannot send a published release back to Draft.

## v1.6.3 candidate preparation and manual attachment

This path does not create a tag, publish a release, or automatically attach
assets. Do not remove the DRAFT designation from `v1.6.3.md` until the exact
candidate content and release qualification evidence have been reviewed. Keep
the active CMake version unchanged while the notes are draft; bump it to 1.6.3
in the same change that makes the notes final. Then qualify the exact resulting
commit.
An earlier commit's CI results do not qualify a later release commit.

1. Freeze the release commit on protected `main`. Verify its version and notes,
   expected CI and native Linux x64, macOS Intel and Apple Silicon checks,
   Windows packaging and verification, and install/import/edit/export smoke
   evidence appropriate to the release. Record any remaining platform limits;
   do not treat a cancelled or skipped check as a pass.
2. As the repository owner, dispatch **Prepare manual release** from `main`
   with `v163_source_sha` set to the exact 40-character commit ID and
   `v163_preparation_approval` set to
   `PREPARE-v1.6.3-WINDOWS-X64-SOURCE-BUILDS`. This approves offline
   preparation only. Verify the successful run matches protected `main`, then
   download its unexpired `manual-release-assets` artifact. Check that its
   `SOURCE_COMMIT.txt` is exactly the frozen commit followed by one LF.
3. On that checkout, run
   `python3 packaging/verify_release_assets.py --version 1.6.3 --directory release`
   with `release` pointing to the extracted artifact's release directory, and
   verify `SHA256SUMS.txt` with `sha256sum --check SHA256SUMS.txt` from that
   directory. Review the assembled `release-notes.md`, source archive and
   SBOM. Do not reuse packages from a generic Windows CI run.
4. Only after these checks, the owner can prepare the GitHub release in the UI
   against the verified commit and manually attach the installer, ZIP, SPDX
   JSON, corresponding third-party sources TAR, and `SHA256SUMS.txt`. Do not
   attach provenance or offline notes as downloadable assets, add experimental
   installers, or mix builds. Verify the displayed target and all five uploaded
   files before publishing the stable release. After publication, download the
   public assets and re-check their hashes.
