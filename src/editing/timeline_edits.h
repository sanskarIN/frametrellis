// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include "editing/edit_command.h"

#include <memory>

/// Factories for the undoable timeline edits offered by the editor.
namespace ft::edits {

std::unique_ptr<EditCommand> addTrack(TrackKind kind, const QString& name, int index = -1,
                                      const Id& trackId = {});
std::unique_ptr<EditCommand> removeTrack(const Id& trackId);
std::unique_ptr<EditCommand> moveTrack(const Id& trackId, int newIndex);
/// Duplicate a whole track with independent clip/transition ids. One undoable edit,
/// preserving placements, adjustments, transitions, visibility, mute and lock state.
std::unique_ptr<EditCommand> duplicateTrack(const Id& sourceTrackId, const QString& newName,
                                            const Id& newTrackId = {});
std::unique_ptr<EditCommand> renameTrack(const Id& trackId, const QString& name);
std::unique_ptr<EditCommand> setTrackMuted(const Id& trackId, bool muted);
std::unique_ptr<EditCommand> setTrackHidden(const Id& trackId, bool hidden);
std::unique_ptr<EditCommand> setTrackLocked(const Id& trackId, bool locked);
/// Lock or unlock the entire sequence in one undo step without changing visibility or mute.
std::unique_ptr<EditCommand> setAllTracksLocked(bool locked);

/// Places a new clip; fails if the range is occupied.
std::unique_ptr<EditCommand> addClip(const Id& trackId, const Clip& clip);
/// Add matched video/audio excerpts in one atomic, undoable edit.
/// Both clips must use the same source and exact [start, sourceIn, duration] and
/// target distinct tracks of the appropriate kind. Does not persist a linked group.
std::unique_ptr<EditCommand> addSynchronizedSourceClips(const Id& videoTrackId,
                                                        const Clip& videoClip,
                                                        const Id& audioTrackId,
                                                        const Clip& audioClip);
/// Copies a clip to the end of its current track, retaining source trims and effects. The
/// source clip's transitions are not copied. The operation is a single undoable edit.
std::unique_ptr<EditCommand> duplicateClip(const Id& clipId, const Id& newClipId = {});
/// Duplicates a selection as a time-aligned block after the complete timeline.
/// Keeps track assignments, relative gaps, source trims and adjustments. Existing transitions
/// are not copied. Source ids and destination ids must have the same non-zero count.
/// A failure (including a locked track or overflow) leaves every clip untouched.
std::unique_ptr<EditCommand> duplicateClips(const QList<Id>& clipIds, const QList<Id>& newClipIds);
/// Copy selected clips to the requested timeline frame while preserving inter-clip offsets.
/// Requires a free interval on each original unlocked track; does not ripple existing clips.
/// Duplicate IDs, collisions and boundary errors reject the entire undoable operation.
std::unique_ptr<EditCommand> duplicateClipsAt(const QList<Id>& clipIds, const QList<Id>& newClipIds,
                                              FrameCount start);

std::unique_ptr<EditCommand> removeClips(const QList<Id>& clipIds);
std::unique_ptr<EditCommand> rippleRemoveClip(const Id& clipId);
std::unique_ptr<EditCommand> moveClip(const Id& clipId, const Id& targetTrackId, FrameCount start);
/// Move a selection together by a signed number of frames. Keeps relative spacing, refuses
/// collisions and invalid transitions, and commits as one atomic undoable edit.
std::unique_ptr<EditCommand> nudgeClips(const QList<Id>& clipIds, FrameCount delta);
/// Make space across all tracks at a common boundary, shifting following clips
/// without changing their source trims, automation or transition identities.
/// Sequence markers at/after the cut and eligible subtitle cues also move, with
/// their exact rational-frame timing; spanning captions reject the whole edit.
/// Affected locked tracks, intersecting clips and invalid cuts reject the operation.
std::unique_ptr<EditCommand> insertGap(FrameCount frame, FrameCount duration);
/// Insert a source excerpt at its timeline start and shift all following clips on
/// every affected, unlocked track. No clip may span the insertion point.
/// Handles the no-following-clips case (normal placement). Existing cuts,
/// clip IDs and transitions are preserved, and one undo restores the project.
/// Sequence markers at/after the cut and non-spanning subtitle cues move with clips.
/// A subtitle spanning the cut blocks the edit until it is adjusted explicitly.
/// Marker, subtitle and clip changes share one atomic undo/redo command.
std::unique_ptr<EditCommand> rippleInsertSourceClip(const Id& trackId, const Clip& clip);
/// Insert synchronized picture and sound excerpts at a shared cut, shifting all
/// subsequent tracks, sequence markers and eligible captions atomically.
/// Video must be muted and sound audible so the soundtrack plays exactly once.
/// Rejects invalid pairs, locked lanes, spanning cuts, unsafe transitions or
/// subtitle boundaries; never leaves half a pair or partial sequence edit.
std::unique_ptr<EditCommand> rippleInsertSynchronizedSourceClips(const Id& videoTrackId,
                                                                 const Clip& videoClip,
                                                                 const Id& audioTrackId,
                                                                 const Clip& audioClip);
/// Remove an interval that contains no clip frames on any track, moving later
/// clips earlier as one undoable change. Locked affected tracks and intersecting
/// clips reject the operation without modifying the project. Markers and captions
/// at/after the removed interval shift back in the same undo step. Markers within
/// that interval or subtitles intersecting it must be moved first.
std::unique_ptr<EditCommand> removeEmptyTime(FrameCount frame, FrameCount duration);
std::unique_ptr<EditCommand> trimClipStart(const Id& clipId, FrameCount newStart);
std::unique_ptr<EditCommand> trimClipEnd(const Id& clipId, FrameCount newEnd);
/// Replaces one clip's source in-place, preserving timing, track, ID and scalar clip
/// properties, clearing source-anchored automation. One undo/redo restores everything.
std::unique_ptr<EditCommand> replaceClipSource(const Id& clipId, const Id& newAssetId,
                                               FrameCount newSourceIn);
/// Slip selected time-based clips through their source without moving their timeline edges.
/// All clips must fit, keep required transition handles and be on unlocked tracks.
/// The command is atomic and undoable, even for multi-track selections.
std::unique_ptr<EditCommand> slipClips(const QList<Id>& clipIds, FrameCount delta);
/// Rolls the shared cut after the outgoing clip. Source trims, fades and existing
/// transitions are validated atomically; the edit is one undo/redo step.
std::unique_ptr<EditCommand> rollCut(const Id& fromClipId, FrameCount delta);
/// Splits every given clip that spans the frame. Fails when none does.
std::unique_ptr<EditCommand> splitClips(const QList<Id>& clipIds, FrameCount frame);
/// Updates clip properties; consecutive updates of the same clip merge into one undo step.
std::unique_ptr<EditCommand> setClipProperties(const Id& clipId, const ClipProperties& properties,
                                               const QString& text);
/// Applies copied volume, picture and fade settings to multiple clips as one undo step.
/// Fade lengths are shortened to fit each destination clip's duration.
std::unique_ptr<EditCommand> pasteClipProperties(const QList<Id>& clipIds,
                                                 const ClipProperties& properties);
/// Toggle audio muting for all selected clips without altering their other adjustments.
std::unique_ptr<EditCommand> muteClips(const QList<Id>& clipIds, bool muted);
/// Batch fade one end of every selected clip, clamped to its remaining duration.
/// Reject missing, duplicated and locked clips atomically; preserve other properties.
std::unique_ptr<EditCommand> setClipFades(const QList<Id>& clipIds, FrameCount frames,
                                          bool fadeOut);
/// Set an identical linear audio gain (0.0 to 4.0) on selected clips atomically.
/// Reject invalid inputs, duplicate/missing IDs and locked tracks; preserve all other properties.
std::unique_ptr<EditCommand> setClipGains(const QList<Id>& clipIds, double gain);
/// Apply a common stereo balance to selected clips, preserving gain/fades/automation.
/// Requires stereo sources and unlocked tracks. Validates all clips before the edit.
std::unique_ptr<EditCommand> setClipBalances(const QList<Id>& clipIds, double balance);
/// Set a common base opacity on video-track clips without modifying opacity keyframes.
/// Mixed audio/video selection, locked tracks and invalid values are rejected atomically.
std::unique_ptr<EditCommand> setClipOpacities(const QList<Id>& clipIds, double opacity);
/// Set a shared brightness, contrast or saturation value across video clips.
/// Validate every clip and track first so a failed batch never partially edits.
std::unique_ptr<EditCommand> setClipVideoAdjustment(const QList<Id>& clipIds,
                                                    const QString& property, double value);
/// Reset picture adjustments and opacity curves without changing sound or fades.
std::unique_ptr<EditCommand> resetClipPictures(const QList<Id>& clipIds);
std::unique_ptr<EditCommand> resetClipPicture(const Id& clipId);

/// Source-anchored audio automation. Changes at the same point merge until breakMerge().
std::unique_ptr<EditCommand> setAudioKeyframe(const Id& clipId, FrameCount sourceFrame,
                                              double decibels);
std::unique_ptr<EditCommand> removeAudioKeyframe(const Id& clipId, FrameCount sourceFrame);
std::unique_ptr<EditCommand> clearAudioKeyframes(const Id& clipId);
std::unique_ptr<EditCommand> setOpacityKeyframe(const Id& clipId, FrameCount sourceFrame,
                                                double opacity);
std::unique_ptr<EditCommand> removeOpacityKeyframe(const Id& clipId, FrameCount sourceFrame);
std::unique_ptr<EditCommand> clearOpacityKeyframes(const Id& clipId);
std::unique_ptr<EditCommand> setTransformKeyframe(const Id& clipId, FrameCount sourceFrame,
                                                  const VideoTransform& value);
/// Bake ordinary transform points as one edit without merging into nearby gestures.
std::unique_ptr<EditCommand> insertTransformKeyframes(const Id& clipId,
                                                      std::vector<TransformKeyframe> keyframes);
std::unique_ptr<EditCommand> removeTransformKeyframe(const Id& clipId, FrameCount sourceFrame);
std::unique_ptr<EditCommand> clearTransformKeyframes(const Id& clipId);

/// Adds a transition at the cut after the clip. The id lets callers select the new transition.
std::unique_ptr<EditCommand> addTransition(const Id& fromClipId, FrameCount duration,
                                           const Id& transitionId = {});
/// Changes a transition's length; consecutive changes of the same transition merge.
std::unique_ptr<EditCommand> setTransitionDuration(const Id& transitionId, FrameCount duration);
std::unique_ptr<EditCommand> removeTransition(const Id& transitionId);

} // namespace ft::edits
