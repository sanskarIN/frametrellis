// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "timeline/timeline.h"

#include <QHash>
#include <QTest>

#include <algorithm>
#include <limits>

using namespace ft;

namespace {

const Id kVideoAsset = QStringLiteral("asset-video");
const Id kAlternateVideoAsset = QStringLiteral("asset-video-alternate");
const Id kAudioAsset = QStringLiteral("asset-audio");
const Id kStillAsset = QStringLiteral("asset-still");

SourceLookup testSources()
{
    return [](const Id& id) -> std::optional<SourceLimits> {
        if (id == kVideoAsset) {
            return SourceLimits{FrameCount{250}, true, true};
        }
        if (id == kAlternateVideoAsset) {
            return SourceLimits{FrameCount{150}, true, true};
        }
        if (id == kAudioAsset) {
            return SourceLimits{FrameCount{500}, false, true};
        }
        if (id == kStillAsset) {
            return SourceLimits{std::nullopt, true, false};
        }
        return std::nullopt;
    };
}

Clip makeClip(const QString& id, const Id& asset, FrameCount start, FrameCount in,
              FrameCount duration)
{
    Clip c;
    c.id = id;
    c.assetId = asset;
    c.start = start;
    c.sourceIn = in;
    c.duration = duration;
    return c;
}

// V1 holds "a" (0-100, media 50-150) and "b" (100-200, media 50-150) of the 250-frame video, so
// the cut at 100 has 100 frames of media after "a" and 50 before "b".
Timeline timelineWithCut();

Timeline makeTimeline()
{
    Timeline t;
    Track v1;
    v1.id = QStringLiteral("v1");
    v1.name = QStringLiteral("V1");
    v1.kind = TrackKind::Video;
    Track v2 = v1;
    v2.id = QStringLiteral("v2");
    v2.name = QStringLiteral("V2");
    Track a1;
    a1.id = QStringLiteral("a1");
    a1.name = QStringLiteral("A1");
    a1.kind = TrackKind::Audio;
    (void)t.insertTrack(v1);
    (void)t.insertTrack(v2);
    (void)t.insertTrack(a1);
    return t;
}

Timeline timelineWithCut()
{
    Timeline t = makeTimeline();
    (void)t.insertClip(QStringLiteral("v1"), makeClip(QStringLiteral("a"), kVideoAsset, 0, 50, 100),
                       testSources());
    (void)t.insertClip(QStringLiteral("v1"),
                       makeClip(QStringLiteral("b"), kVideoAsset, 100, 50, 100), testSources());
    return t;
}

} // namespace

class TimelineTest : public QObject
{
    Q_OBJECT

private slots:
    void rejectsExtremeTrimPositionsBeforeComputingOffsets()
    {
        Timeline t = makeTimeline();
        const Id clipId = QStringLiteral("trim-target");
        const auto sources = testSources();
        QVERIFY(t.insertClip(QStringLiteral("v1"), makeClip(clipId, kVideoAsset, 20, 50, 80),
                             sources));
        const Timeline before = t;
        for (const FrameCount invalid : {std::numeric_limits<FrameCount>::min(),
                                         FrameCount{-1}, kMaxTimelineFrames + 1,
                                         std::numeric_limits<FrameCount>::max()}) {
            const Status start = t.trimClipStart(clipId, invalid, sources);
            QVERIFY(!start);
            QCOMPARE(start.error().code, ErrorCode::OutOfRange);
            QVERIFY(t == before);

            const Status end = t.trimClipEnd(clipId, invalid, sources);
            QVERIFY(!end);
            QCOMPARE(end.error().code, ErrorCode::OutOfRange);
            QVERIFY(t == before);
        }
        QVERIFY(t.trimClipStart(clipId, 0, sources));
        QCOMPARE(t.clip(clipId)->sourceIn, FrameCount{30});
        QVERIFY(t.trimClipEnd(clipId, 80, sources));
        QCOMPARE(t.clip(clipId)->duration, FrameCount{80});
    }

    void insertedTracksRejectInvalidNamesAndIds()
    {
        Timeline timeline = timelineWithCut();
        const int baseline = timeline.trackCount();
        Track added;
        added.id = QStringLiteral("new-track");
        added.kind = TrackKind::Video;
        added.name = QStringLiteral("  ");
        QVERIFY(!timeline.insertTrack(added));
        added.name = QString(65, QLatin1Char('x'));
        QVERIFY(!timeline.insertTrack(added));
        added.name = QStringLiteral("Overlay");

        added.id = QStringLiteral("a"); // existing clip id
        QVERIFY(!timeline.insertTrack(added));
        added.id = QStringLiteral("new-track");
        added.clips.push_back(makeClip(QStringLiteral("duplicate"), kStillAsset, 0, 0, 10));
        added.clips.push_back(makeClip(QStringLiteral("duplicate"), kStillAsset, 20, 0, 10));
        QVERIFY(!timeline.insertTrack(added));
        added.clips.back().id = added.id; // collides with incoming track id
        QVERIFY(!timeline.insertTrack(added));
        added.clips.back().id = QStringLiteral("distinct");
        QVERIFY(timeline.insertTrack(added));
        QCOMPARE(timeline.trackCount(), baseline + 1);
        QVERIFY(timeline.validate(testSources()));
    }

    void restoredTracksRequireValidNames()
    {
        Timeline timeline = makeTimeline();
        std::vector<Track> tracks = timeline.tracks();
        tracks.front().name = QStringLiteral(" ");
        timeline.restoreTracks(tracks);
        QVERIFY(!timeline.validate(testSources()));
        tracks.front().name = QString(65, QLatin1Char('a'));
        timeline.restoreTracks(tracks);
        QVERIFY(!timeline.validate(testSources()));
        tracks.front().name = QStringLiteral("V1");
        timeline.restoreTracks(tracks);
        QVERIFY(timeline.validate(testSources()));
    }

    void clipEndpointsRejectOverflowBeforeCalculatingEnd()
    {
        Timeline t = makeTimeline();
        Clip c = makeClip(QStringLiteral("extreme-clip"), kStillAsset,
                          std::numeric_limits<FrameCount>::max(), 0, 10);
        QVERIFY(!t.insertClip(QStringLiteral("v1"), c, testSources()));
        c.start = 0;
        c.sourceIn = std::numeric_limits<FrameCount>::max();
        QVERIFY(!t.insertClip(QStringLiteral("v1"), c, testSources()));
        c.sourceIn = 0;
        c.duration = kMaxTimelineFrames + 1;
        QVERIFY(!t.insertClip(QStringLiteral("v1"), c, testSources()));
        QCOMPARE(t.clipCount(), 0);
    }

    void freeRangeRejectsInvalidBounds()
    {
        const Timeline t = makeTimeline();
        const Id track = QStringLiteral("v1");
        QVERIFY(t.isRangeFree(track, 0, 10));
        QVERIFY(!t.isRangeFree(track, -1, 10));
        QVERIFY(!t.isRangeFree(track, 0, 0));
        QVERIFY(!t.isRangeFree(track, kMaxTimelineFrames, 1));
        QVERIFY(!t.isRangeFree(track, kMaxTimelineFrames - 2, 3));
        QVERIFY(t.isRangeFree(track, kMaxTimelineFrames - 2, 2));
        QVERIFY(!t.isRangeFree(QStringLiteral("missing"), 0, 1));
    }

    void fadeValidationRejectsHugeValuesSafely()
    {
        Timeline t = makeTimeline();
        Clip c = makeClip(QStringLiteral("huge-fade"), kStillAsset, 0, 0, 20);
        c.properties.fadeIn = std::numeric_limits<FrameCount>::max();
        c.properties.fadeOut = std::numeric_limits<FrameCount>::max();
        QVERIFY(!t.insertClip(QStringLiteral("v1"), c, testSources()));
        QCOMPARE(t.clipCount(), 0);
        c.properties.fadeIn = 5;
        c.properties.fadeOut = 15;
        QVERIFY(t.insertClip(QStringLiteral("v1"), c, testSources()));
    }

    void insertKeepsClipsSorted()
    {
        Timeline t = makeTimeline();
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("c2"), kVideoAsset, 100, 0, 50),
                             testSources()));
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("c1"), kVideoAsset, 0, 0, 50), testSources()));
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("c3"), kVideoAsset, 50, 0, 50),
                             testSources()));
        const Track* v1 = t.track(QStringLiteral("v1"));
        QCOMPARE(v1->clips.size(), size_t{3});
        QCOMPARE(v1->clips[0].id, QStringLiteral("c1"));
        QCOMPARE(v1->clips[1].id, QStringLiteral("c3"));
        QCOMPARE(v1->clips[2].id, QStringLiteral("c2"));
        QCOMPARE(t.duration(), FrameCount{150});
        QCOMPARE(t.clipCount(), 3);
        QVERIFY(t.validate(testSources()));
    }

    void insertRejectsOverlapAndBadRanges()
    {
        Timeline t = makeTimeline();
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("c1"), kVideoAsset, 10, 0, 50),
                             testSources()));
        const Timeline before = t;
        Status overlap =
            t.insertClip(QStringLiteral("v1"),
                         makeClip(QStringLiteral("c2"), kVideoAsset, 59, 0, 10), testSources());
        QVERIFY(!overlap);
        QCOMPARE(overlap.error().code, ErrorCode::Conflict);
        // Touching clips are fine (end is exclusive).
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("c3"), kVideoAsset, 60, 0, 10),
                             testSources()));
        // Past the end of the source.
        QCOMPARE(t.insertClip(QStringLiteral("v2"),
                              makeClip(QStringLiteral("c4"), kVideoAsset, 0, 200, 51),
                              testSources())
                     .error()
                     .code,
                 ErrorCode::OutOfRange);
        // Zero duration and negative positions.
        QVERIFY(!t.insertClip(QStringLiteral("v2"),
                              makeClip(QStringLiteral("c5"), kVideoAsset, 0, 0, 0), testSources()));
        QVERIFY(!t.insertClip(QStringLiteral("v2"),
                              makeClip(QStringLiteral("c6"), kVideoAsset, -1, 0, 5),
                              testSources()));
        // Unknown media and unknown track.
        QCOMPARE(t.insertClip(QStringLiteral("v2"),
                              makeClip(QStringLiteral("c7"), QStringLiteral("nope"), 0, 0, 5),
                              testSources())
                     .error()
                     .code,
                 ErrorCode::NotFound);
        QCOMPARE(t.insertClip(QStringLiteral("zz"),
                              makeClip(QStringLiteral("c8"), kVideoAsset, 0, 0, 5), testSources())
                     .error()
                     .code,
                 ErrorCode::NotFound);
        // Duplicate clip id.
        QVERIFY(!t.insertClip(QStringLiteral("v2"),
                              makeClip(QStringLiteral("c1"), kVideoAsset, 0, 0, 5), testSources()));
        QCOMPARE(t.track(QStringLiteral("v2"))->clips.size(), size_t{0});
        QVERIFY(before.track(QStringLiteral("v1"))->clips.size() == 1);
    }

    void trackKindCompatibility()
    {
        Timeline t = makeTimeline();
        // Audio-only media cannot go on a video track and stills cannot go on audio tracks.
        QVERIFY(!t.insertClip(QStringLiteral("v1"),
                              makeClip(QStringLiteral("c1"), kAudioAsset, 0, 0, 10),
                              testSources()));
        QVERIFY(!t.insertClip(QStringLiteral("a1"),
                              makeClip(QStringLiteral("c2"), kStillAsset, 0, 0, 10),
                              testSources()));
        // Video files with audio can be used on audio tracks.
        QVERIFY(t.insertClip(QStringLiteral("a1"),
                             makeClip(QStringLiteral("c3"), kVideoAsset, 0, 0, 10), testSources()));
        // Stills are unbounded.
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("c4"), kStillAsset, 0, 5000, 100000),
                             testSources()));
    }

    void moveClipWithinAndAcrossTracks()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("c1"), kVideoAsset, 0, 0, 50), testSources());
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("c2"), kVideoAsset, 100, 0, 50), testSources());
        QVERIFY(t.moveClip(QStringLiteral("c1"), QStringLiteral("v1"), 200, testSources()));
        QCOMPARE(t.track(QStringLiteral("v1"))->clips.back().id, QStringLiteral("c1"));
        QCOMPARE(t.clip(QStringLiteral("c1"))->start, FrameCount{200});
        // Moving onto another clip is refused and leaves the clip in place.
        QCOMPARE(
            t.moveClip(QStringLiteral("c1"), QStringLiteral("v1"), 120, testSources()).error().code,
            ErrorCode::Conflict);
        QCOMPARE(t.clip(QStringLiteral("c1"))->start, FrameCount{200});
        // Overlapping itself while moving is allowed.
        QVERIFY(t.moveClip(QStringLiteral("c1"), QStringLiteral("v1"), 190, testSources()));
        QVERIFY(t.moveClip(QStringLiteral("c1"), QStringLiteral("v2"), 120, testSources()));
        QCOMPARE(t.trackOfClip(QStringLiteral("c1"))->id, QStringLiteral("v2"));
        QVERIFY(!t.moveClip(QStringLiteral("c1"), QStringLiteral("v2"), -5, testSources()));
        QVERIFY(t.validate(testSources()));
    }

    void trimStartAndEnd()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("c1"), kVideoAsset, 100, 20, 50), testSources());
        // Trimming the start inward advances the source in-point.
        QVERIFY(t.trimClipStart(QStringLiteral("c1"), 110, testSources()));
        const Clip* c = t.clip(QStringLiteral("c1"));
        QCOMPARE(c->start, FrameCount{110});
        QCOMPARE(c->sourceIn, FrameCount{30});
        QCOMPARE(c->duration, FrameCount{40});
        QCOMPARE(c->end(), FrameCount{150});
        // Extending beyond the first source frame is refused.
        QVERIFY(!t.trimClipStart(QStringLiteral("c1"), 79, testSources()));
        QVERIFY(t.trimClipStart(QStringLiteral("c1"), 80, testSources()));
        QCOMPARE(t.clip(QStringLiteral("c1"))->sourceIn, FrameCount{0});
        // End trims are limited by the source length (250 frames).
        QVERIFY(t.trimClipEnd(QStringLiteral("c1"), 330, testSources()));
        QVERIFY(!t.trimClipEnd(QStringLiteral("c1"), 331, testSources()));
        QVERIFY(!t.trimClipEnd(QStringLiteral("c1"), 80, testSources())); // zero length
        QVERIFY(t.trimClipEnd(QStringLiteral("c1"), 81, testSources()));
        QCOMPARE(t.clip(QStringLiteral("c1"))->duration, FrameCount{1});
    }

    void replacingSourceRetainsCutPropertiesAndClearsSourceAutomation()
    {
        Timeline t = makeTimeline();
        const SourceLookup sources = testSources();
        Clip clip = makeClip(QStringLiteral("clip"), kVideoAsset, 80, 20, 40);
        clip.properties.gain = 0.75;
        clip.properties.fadeIn = 4;
        clip.properties.fadeOut = 6;
        QVERIFY(t.insertClip(QStringLiteral("v1"), clip, sources));
        QVERIFY(t.setAudioKeyframe(clip.id, 25, -9.0, sources));
        QVERIFY(t.setOpacityKeyframe(clip.id, 30, 0.5, sources));
        const Clip original = *t.clip(clip.id);
        QVERIFY(!original.audioKeyframes.empty());
        QVERIFY(!original.opacityKeyframes.empty());

        QVERIFY(t.replaceClipSource(clip.id, kAlternateVideoAsset, 70, sources));
        const Clip* replaced = t.clip(clip.id);
        QVERIFY(replaced);
        QCOMPARE(replaced->id, original.id);
        QCOMPARE(replaced->assetId, kAlternateVideoAsset);
        QCOMPARE(replaced->sourceIn, FrameCount{70});
        QCOMPARE(replaced->start, original.start);
        QCOMPARE(replaced->duration, original.duration);
        QCOMPARE(replaced->properties, original.properties);
        QVERIFY(replaced->audioKeyframes.empty());
        QVERIFY(replaced->opacityKeyframes.empty());
        QVERIFY(replaced->transformKeyframes.empty());
        QCOMPARE(t.trackOfClip(clip.id)->id, QStringLiteral("v1"));
        QVERIFY(t.validate(sources));
        const Timeline after = t;
        QVERIFY(t.replaceClipSource(clip.id, kAlternateVideoAsset, 70, sources));
        QCOMPARE(t, after);
    }

    void replacingSourceRejectsIncompatibleLockedMissingAndInvalidHandles()
    {
        const SourceLookup sources = testSources();
        Timeline t = makeTimeline();
        const Clip clip = makeClip(QStringLiteral("clip"), kVideoAsset, 80, 20, 40);
        QVERIFY(t.insertClip(QStringLiteral("v1"), clip, sources));
        const Timeline original = t;
        QVERIFY(!t.replaceClipSource(QStringLiteral("absent"), kAlternateVideoAsset, 10, sources));
        QVERIFY(!t.replaceClipSource(clip.id, QStringLiteral("absent"), 10, sources));
        QVERIFY(!t.replaceClipSource(clip.id, kAudioAsset, 10, sources));
        QVERIFY(!t.replaceClipSource(clip.id, kStillAsset, 0, sources));
        QVERIFY(!t.replaceClipSource(clip.id, kAlternateVideoAsset, -1, sources));
        QVERIFY(!t.replaceClipSource(clip.id, kAlternateVideoAsset, 120, sources));
        QCOMPARE(t, original);
        QVERIFY(t.setTrackLocked(QStringLiteral("v1"), true));
        const Timeline locked = t;
        QVERIFY(!t.replaceClipSource(clip.id, kAlternateVideoAsset, 10, sources));
        QCOMPARE(t, locked);

        // The new media's exact visible range fits, but a dissolve would need
        // additional outgoing frames, so it must never be silently destroyed.
        Timeline withTransition = timelineWithCut();
        QVERIFY(withTransition.addTransition(QStringLiteral("a"), 10, sources));
        const Timeline beforeTransition = withTransition;
        QVERIFY(!withTransition.replaceClipSource(QStringLiteral("a"), kAlternateVideoAsset, 50,
                                                  sources));
        QCOMPARE(withTransition, beforeTransition);
    }

    void slipPreservesPlacementAndDuration()
    {
        Timeline t = makeTimeline();
        const SourceLookup sources = testSources();
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("clip"), kVideoAsset, 100, 20, 50), sources));
        const Timeline before = t;
        QVERIFY(t.slipClip(QStringLiteral("clip"), 40, sources));
        const Clip* changed = t.clip(QStringLiteral("clip"));
        QVERIFY(changed);
        QCOMPARE(changed->start, FrameCount{100});
        QCOMPARE(changed->duration, FrameCount{50});
        QCOMPARE(changed->sourceIn, FrameCount{40});
        QCOMPARE(changed->sourceOut(), FrameCount{90});
        QCOMPARE(t.duration(), before.duration());
        QCOMPARE(t.track(QStringLiteral("v1"))->clips.size(), size_t{1});
        QVERIFY(t.validate(sources));
        // No-op slips do not perturb the timeline.
        const Timeline after = t;
        QVERIFY(t.slipClip(QStringLiteral("clip"), 40, sources));
        QCOMPARE(t, after);
    }

    void slipRefusesOutOfRangeLockedAndStillClips()
    {
        Timeline t = makeTimeline();
        const SourceLookup sources = testSources();
        QVERIFY(t.insertClip(QStringLiteral("v1"),
                             makeClip(QStringLiteral("clip"), kVideoAsset, 0, 50, 100), sources));
        const Timeline original = t;
        QVERIFY(!t.slipClip(QStringLiteral("clip"), -1, sources));
        QVERIFY(!t.slipClip(QStringLiteral("clip"), 151, sources));
        QVERIFY(!t.slipClip(QStringLiteral("missing"), 5, sources));
        QCOMPARE(t, original);

        QVERIFY(t.setTrackLocked(QStringLiteral("v1"), true));
        const Timeline locked = t;
        QVERIFY(!t.slipClip(QStringLiteral("clip"), 55, sources));
        QCOMPARE(t, locked);
        QVERIFY(t.setTrackLocked(QStringLiteral("v1"), false));

        QVERIFY(t.insertClip(QStringLiteral("v2"),
                             makeClip(QStringLiteral("still"), kStillAsset, 0, 0, 50), sources));
        const Timeline withStill = t;
        QVERIFY(!t.slipClip(QStringLiteral("still"), 5, sources));
        QCOMPARE(t, withStill);
    }

    void slipProtectsTransitionHandles()
    {
        Timeline t = timelineWithCut();
        const SourceLookup sources = testSources();
        const Result<Id> added = t.addTransition(QStringLiteral("a"), 20, sources);
        QVERIFY(added);
        const Timeline before = t;
        // Incoming b has a 10-frame pre-roll handle. Moving its in to frame 9
        // would shorten the handle; the existing dissolve must not disappear.
        QVERIFY(!t.slipClip(QStringLiteral("b"), 9, sources));
        QCOMPARE(t, before);
        QVERIFY(t.slipClip(QStringLiteral("b"), 20, sources));
        QCOMPARE(t.transition(*added)->duration, FrameCount{20});
        QCOMPARE(t.clip(QStringLiteral("b"))->start, FrameCount{100});
        QVERIFY(t.validate(sources));
    }

    void rollingCutPreservesOuterEdgesSourceOutAndProperties()
    {
        Timeline t = timelineWithCut();
        const SourceLookup sources = testSources();
        const Timeline original = t;
        const FrameCount originalEnd = t.duration();
        QVERIFY(t.rollCut(QStringLiteral("a"), 20, sources));
        const Clip* a = t.clip(QStringLiteral("a"));
        const Clip* b = t.clip(QStringLiteral("b"));
        QCOMPARE(a->start, FrameCount{0});
        QCOMPARE(a->sourceIn, FrameCount{50});
        QCOMPARE(a->duration, FrameCount{120});
        QCOMPARE(b->start, FrameCount{120});
        QCOMPARE(b->sourceIn, FrameCount{70});
        QCOMPARE(b->duration, FrameCount{80});
        QCOMPARE(b->sourceOut(), FrameCount{150});
        QCOMPARE(t.duration(), originalEnd);
        QVERIFY(t.validate(sources));

        QVERIFY(t.rollCut(QStringLiteral("a"), -30, sources));
        a = t.clip(QStringLiteral("a"));
        b = t.clip(QStringLiteral("b"));
        QCOMPARE(a->duration, FrameCount{90});
        QCOMPARE(b->start, FrameCount{90});
        QCOMPARE(b->sourceIn, FrameCount{40});
        QCOMPARE(b->duration, FrameCount{110});
        QCOMPARE(b->sourceOut(), FrameCount{150});
        QCOMPARE(t.duration(), originalEnd);
        QVERIFY(t.validate(sources));
        QVERIFY(t.rollCut(QStringLiteral("a"), 10, sources));
        QCOMPARE(t, original);
    }

    void rollingCutRejectsNonAdjacentLockedAndExhaustedMedia()
    {
        const SourceLookup sources = testSources();
        Timeline t = timelineWithCut();
        const Timeline original = t;
        QVERIFY(!t.rollCut(QStringLiteral("missing"), 1, sources));
        QVERIFY(!t.rollCut(QStringLiteral("b"), 1, sources));
        QVERIFY(!t.rollCut(QStringLiteral("a"), 0, sources));
        QVERIFY(!t.rollCut(QStringLiteral("a"), -100, sources));
        QVERIFY(!t.rollCut(QStringLiteral("a"), 100, sources));
        QCOMPARE(t, original);

        QVERIFY(t.setTrackLocked(QStringLiteral("v1"), true));
        const Timeline locked = t;
        QVERIFY(!t.rollCut(QStringLiteral("a"), 1, sources));
        QCOMPARE(t, locked);

        Timeline gap = makeTimeline();
        QVERIFY(gap.insertClip(QStringLiteral("v1"),
                               makeClip(QStringLiteral("a"), kVideoAsset, 0, 10, 50), sources));
        QVERIFY(gap.insertClip(QStringLiteral("v1"),
                               makeClip(QStringLiteral("b"), kVideoAsset, 70, 50, 50), sources));
        const Timeline beforeGap = gap;
        QVERIFY(!gap.rollCut(QStringLiteral("a"), 1, sources));
        QCOMPARE(gap, beforeGap);

        Timeline limited = makeTimeline();
        QVERIFY(limited.insertClip(QStringLiteral("v1"),
                                   makeClip(QStringLiteral("a"), kVideoAsset, 0, 150, 100),
                                   sources));
        QVERIFY(limited.insertClip(
            QStringLiteral("v1"), makeClip(QStringLiteral("b"), kVideoAsset, 100, 5, 80), sources));
        const Timeline beforeLimited = limited;
        QVERIFY(!limited.rollCut(QStringLiteral("a"), 1, sources));  // outgoing source exhausted
        QVERIFY(!limited.rollCut(QStringLiteral("a"), -6, sources)); // incoming has no preroll
        QCOMPARE(limited, beforeLimited);
    }

    void rollingCutPreservesFadesAndRejectsStillSources()
    {
        const SourceLookup sources = testSources();
        Timeline t = makeTimeline();
        Clip a = makeClip(QStringLiteral("a"), kVideoAsset, 0, 50, 100);
        Clip b = makeClip(QStringLiteral("b"), kVideoAsset, 100, 50, 100);
        a.properties.fadeOut = 95;
        b.properties.fadeIn = 95;
        QVERIFY(t.insertClip(QStringLiteral("v1"), a, sources));
        QVERIFY(t.insertClip(QStringLiteral("v1"), b, sources));
        const Timeline before = t;
        QVERIFY(!t.rollCut(QStringLiteral("a"), 10, sources));  // incoming fade would not fit
        QVERIFY(!t.rollCut(QStringLiteral("a"), -10, sources)); // outgoing fade would not fit
        QCOMPARE(t, before);
        QVERIFY(t.rollCut(QStringLiteral("a"), 3, sources));
        QCOMPARE(t.clip(QStringLiteral("a"))->properties, a.properties);
        QCOMPARE(t.clip(QStringLiteral("b"))->properties, b.properties);

        Timeline stills = makeTimeline();
        QVERIFY(stills.insertClip(QStringLiteral("v1"),
                                  makeClip(QStringLiteral("still"), kStillAsset, 0, 0, 30),
                                  sources));
        QVERIFY(stills.insertClip(QStringLiteral("v1"),
                                  makeClip(QStringLiteral("video"), kVideoAsset, 30, 20, 40),
                                  sources));
        const Timeline unchanged = stills;
        QVERIFY(!stills.rollCut(QStringLiteral("still"), 1, sources));
        QCOMPARE(stills, unchanged);
    }

    void rollingCutKeepsDissolvesAndRefusesLostHandles()
    {
        const SourceLookup sources = testSources();
        Timeline t = timelineWithCut();
        const Result<Id> tr = t.addTransition(QStringLiteral("a"), 20, sources);
        QVERIFY(tr);
        QVERIFY(t.rollCut(QStringLiteral("a"), 20, sources));
        QCOMPARE(t.transition(*tr)->duration, FrameCount{20});
        QCOMPARE(t.transition(*tr)->fromClip, QStringLiteral("a"));
        QCOMPARE(t.transition(*tr)->toClip, QStringLiteral("b"));
        const Timeline accepted = t;
        QVERIFY(!t.rollCut(QStringLiteral("a"), -65, sources));
        QCOMPARE(t, accepted);
        QVERIFY(t.validate(sources));
    }

    void trimRespectsNeighbours()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("a"), kVideoAsset, 0, 0, 50), testSources());
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("b"), kVideoAsset, 60, 50, 50), testSources());
        QVERIFY(!t.trimClipEnd(QStringLiteral("a"), 61, testSources()));
        QVERIFY(t.trimClipEnd(QStringLiteral("a"), 60, testSources()));
        QVERIFY(!t.trimClipStart(QStringLiteral("b"), 59, testSources()));
    }

    void trimClampsFades()
    {
        Timeline t = makeTimeline();
        Clip c = makeClip(QStringLiteral("c1"), kVideoAsset, 0, 0, 100);
        c.properties.fadeIn = 30;
        c.properties.fadeOut = 30;
        (void)t.insertClip(QStringLiteral("v1"), c, testSources());
        QVERIFY(t.trimClipEnd(QStringLiteral("c1"), 40, testSources()));
        const Clip* trimmed = t.clip(QStringLiteral("c1"));
        QVERIFY(trimmed->properties.fadeIn + trimmed->properties.fadeOut <= trimmed->duration);
    }

    void splitClip()
    {
        Timeline t = makeTimeline();
        Clip c = makeClip(QStringLiteral("c1"), kVideoAsset, 100, 10, 60);
        c.properties.gain = 0.5;
        c.properties.fadeIn = 5;
        c.properties.fadeOut = 7;
        (void)t.insertClip(QStringLiteral("v1"), c, testSources());
        QVERIFY(!t.splitClip(QStringLiteral("c1"), 100)); // on the boundary
        QVERIFY(!t.splitClip(QStringLiteral("c1"), 160));
        Result<Id> right = t.splitClip(QStringLiteral("c1"), 130, QStringLiteral("c2"));
        QVERIFY(right);
        QCOMPARE(*right, QStringLiteral("c2"));
        const Clip* left = t.clip(QStringLiteral("c1"));
        const Clip* r = t.clip(QStringLiteral("c2"));
        QCOMPARE(left->duration, FrameCount{30});
        QCOMPARE(left->properties.fadeIn, FrameCount{5});
        QCOMPARE(left->properties.fadeOut, FrameCount{0});
        QCOMPARE(r->start, FrameCount{130});
        QCOMPARE(r->sourceIn, FrameCount{40});
        QCOMPARE(r->duration, FrameCount{30});
        QCOMPARE(r->properties.fadeIn, FrameCount{0});
        QCOMPARE(r->properties.fadeOut, FrameCount{7});
        QCOMPARE(r->properties.gain, 0.5);
        // The pieces are contiguous and cover the original source range.
        QCOMPARE(left->end(), r->start);
        QCOMPARE(left->sourceOut(), r->sourceIn);
        QVERIFY(t.validate(testSources()));
    }

    void rippleRemoveShiftsFollowingClips()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("a"), kVideoAsset, 0, 0, 50), testSources());
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("b"), kVideoAsset, 50, 0, 30), testSources());
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("c"), kVideoAsset, 100, 0, 20), testSources());
        (void)t.insertClip(QStringLiteral("v2"),
                           makeClip(QStringLiteral("d"), kVideoAsset, 100, 0, 20), testSources());
        QVERIFY(t.rippleRemoveClip(QStringLiteral("b")));
        QCOMPARE(t.clip(QStringLiteral("c"))->start, FrameCount{70});
        QCOMPARE(t.clip(QStringLiteral("a"))->start, FrameCount{0});
        QCOMPARE(t.clip(QStringLiteral("d"))->start, FrameCount{100}); // other tracks untouched
        QVERIFY(t.removeClip(QStringLiteral("a")));
        QVERIFY(!t.clip(QStringLiteral("a")));
        QVERIFY(!t.removeClip(QStringLiteral("a")));
    }

    void lockedTracksRejectEdits()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("a"), kVideoAsset, 0, 0, 50), testSources());
        QVERIFY(t.setTrackLocked(QStringLiteral("v1"), true));
        QCOMPARE(
            t.moveClip(QStringLiteral("a"), QStringLiteral("v1"), 10, testSources()).error().code,
            ErrorCode::Conflict);
        QVERIFY(!t.trimClipEnd(QStringLiteral("a"), 40, testSources()));
        QVERIFY(!t.splitClip(QStringLiteral("a"), 20));
        QVERIFY(!t.removeClip(QStringLiteral("a")));
        QVERIFY(!t.insertClip(QStringLiteral("v1"),
                              makeClip(QStringLiteral("b"), kVideoAsset, 60, 0, 10),
                              testSources()));
        QVERIFY(!t.moveClip(QStringLiteral("a"), QStringLiteral("v2"), 0, testSources()));
        QVERIFY(t.setTrackLocked(QStringLiteral("v1"), false));
        QVERIFY(t.moveClip(QStringLiteral("a"), QStringLiteral("v2"), 0, testSources()));
    }

    void trackOperations()
    {
        Timeline t = makeTimeline();
        QVERIFY(t.renameTrack(QStringLiteral("v1"), QStringLiteral("  Main  ")));
        QCOMPARE(t.track(QStringLiteral("v1"))->name, QStringLiteral("Main"));
        QVERIFY(!t.renameTrack(QStringLiteral("v1"), QStringLiteral("   ")));
        QVERIFY(t.moveTrack(QStringLiteral("a1"), 0));
        QCOMPARE(t.tracks().front().id, QStringLiteral("a1"));
        QVERIFY(t.moveTrack(QStringLiteral("a1"), 99)); // clamps to the end
        QCOMPARE(t.tracks().back().id, QStringLiteral("a1"));
        QVERIFY(t.setTrackMuted(QStringLiteral("a1"), true));
        QVERIFY(t.setTrackHidden(QStringLiteral("v2"), true));
        QVERIFY(t.track(QStringLiteral("a1"))->muted);
        QVERIFY(t.track(QStringLiteral("v2"))->hidden);
        Track duplicate;
        duplicate.id = QStringLiteral("v1");
        duplicate.name = QStringLiteral("dup");
        QVERIFY(!t.insertTrack(duplicate));
        Result<Track> removed = t.removeTrack(QStringLiteral("v2"));
        QVERIFY(removed);
        QCOMPARE(t.trackCount(), 2);
        QVERIFY(!t.removeTrack(QStringLiteral("v2")));
    }

    void trackLimit()
    {
        Timeline t;
        for (int i = 0; i < kMaxTracks; ++i) {
            Track track;
            track.id = QStringLiteral("t%1").arg(i);
            track.name = track.id;
            QVERIFY(t.insertTrack(track));
        }
        Track extra;
        extra.id = QStringLiteral("extra");
        extra.name = extra.id;
        QCOMPARE(t.insertTrack(extra).error().code, ErrorCode::OutOfRange);
    }

    void clipPropertyValidation()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("a"), kVideoAsset, 0, 0, 50), testSources());
        ClipProperties p;
        p.gain = 2.0;
        p.muted = true;
        p.video.brightness = 0.25;
        QVERIFY(t.setClipProperties(QStringLiteral("a"), p));
        QCOMPARE(t.clip(QStringLiteral("a"))->properties, p);
        p.gain = 10.0;
        QVERIFY(!t.setClipProperties(QStringLiteral("a"), p));
        p.gain = 1.0;
        p.fadeIn = 40;
        p.fadeOut = 20;
        QVERIFY(!t.setClipProperties(QStringLiteral("a"), p)); // fades exceed the clip
        p.fadeOut = 10;
        QVERIFY(t.setClipProperties(QStringLiteral("a"), p));
        p.video.opacity = 1.5;
        QVERIFY(!t.setClipProperties(QStringLiteral("a"), p));
    }

    void validateDetectsCorruption()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("a"), kVideoAsset, 0, 0, 50), testSources());
        std::vector<Track> tracks = t.tracks();
        tracks[0].clips.push_back(
            makeClip(QStringLiteral("b"), kVideoAsset, 40, 0, 20)); // overlaps
        Timeline corrupted;
        corrupted.restoreTracks(tracks);
        QCOMPARE(corrupted.validate(testSources()).error().code, ErrorCode::InvalidDocument);
        tracks[0].clips.pop_back();
        tracks[1].clips.push_back(
            makeClip(QStringLiteral("a"), kVideoAsset, 0, 0, 20)); // duplicate id
        corrupted.restoreTracks(tracks);
        QVERIFY(!corrupted.validate(testSources()));
    }

    void transitionsNeedTouchingClipsWithMedia()
    {
        Timeline t = timelineWithCut();
        const SourceLookup sources = testSources();
        // Before the cut, "b" has 50 frames of media: at most 2 * 50 + 1 frames.
        QCOMPARE(t.maxTransitionDuration(QStringLiteral("a"), sources), FrameCount{101});
        Result<Id> added = t.addTransition(QStringLiteral("a"), 20, sources);
        QVERIFY2(added, qPrintable(added ? QString() : added.error().message));
        const Transition* tr = t.transitionAfter(QStringLiteral("a"));
        QVERIFY(tr);
        QCOMPARE(tr->id, *added);
        QCOMPARE(tr->toClip, QStringLiteral("b"));
        QCOMPARE(tr->before(), FrameCount{10});
        QCOMPARE(tr->after(), FrameCount{10});
        QVERIFY(t.validate(sources));

        QCOMPARE(t.addTransition(QStringLiteral("a"), 10, sources).error().code,
                 ErrorCode::Conflict); // one transition per cut
        QVERIFY(t.setTransitionDuration(*added, 101, sources));
        QCOMPARE(t.setTransitionDuration(*added, 102, sources).error().code,
                 ErrorCode::OutOfRange); // "b" has only 50 frames before the cut
        QVERIFY(!t.setTransitionDuration(*added, 1, sources));
        QCOMPARE(t.transition(*added)->duration, FrameCount{101});

        // No transition across a gap, at the last clip, or without media past the cut.
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("c"), kVideoAsset, 300, 0, 250), sources);
        QCOMPARE(t.addTransition(QStringLiteral("b"), 10, sources).error().code,
                 ErrorCode::Conflict);
        QVERIFY(!t.addTransition(QStringLiteral("c"), 10, sources));
        QCOMPARE(t.maxTransitionDuration(QStringLiteral("b"), sources), FrameCount{0});
        (void)t.insertClip(QStringLiteral("v2"),
                           makeClip(QStringLiteral("x"), kVideoAsset, 0, 0, 250), sources);
        (void)t.insertClip(QStringLiteral("v2"),
                           makeClip(QStringLiteral("y"), kVideoAsset, 250, 0, 100), sources);
        QCOMPARE(t.maxTransitionDuration(QStringLiteral("x"), sources), FrameCount{0});
        QCOMPARE(t.addTransition(QStringLiteral("x"), 10, sources).error().code,
                 ErrorCode::OutOfRange);

        QVERIFY(t.removeTransition(*added));
        QVERIFY(!t.transitionAfter(QStringLiteral("a")));
        QVERIFY(!t.removeTransition(*added));
    }

    void stillImagesHaveUnlimitedHandles()
    {
        Timeline t = makeTimeline();
        const SourceLookup sources = testSources();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("s1"), kStillAsset, 0, 0, 40), sources);
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("s2"), kStillAsset, 40, 0, 40), sources);
        QCOMPARE(t.maxTransitionDuration(QStringLiteral("s1"), sources), FrameCount{80});
        QVERIFY(t.addTransition(QStringLiteral("s1"), 80, sources));
    }

    void editsKeepOrDropTransitions()
    {
        const SourceLookup sources = testSources();
        {
            // Moving a clip away from the cut removes the transition.
            Timeline t = timelineWithCut();
            QVERIFY(t.addTransition(QStringLiteral("a"), 20, sources));
            QVERIFY(t.moveClip(QStringLiteral("b"), QStringLiteral("v1"), 120, sources));
            QVERIFY(t.tracks()[0].transitions.empty());
        }
        {
            // Trimming at the cut removes it; trimming elsewhere keeps it.
            Timeline t = timelineWithCut();
            QVERIFY(t.addTransition(QStringLiteral("a"), 20, sources));
            QVERIFY(t.trimClipStart(QStringLiteral("a"), 10, sources));
            QCOMPARE(t.tracks()[0].transitions.size(), std::size_t{1});
            QVERIFY(t.trimClipEnd(QStringLiteral("a"), 90, sources));
            QVERIFY(t.tracks()[0].transitions.empty());
        }
        {
            // Splitting the outgoing clip hands the transition to its right part.
            Timeline t = timelineWithCut();
            QVERIFY(t.addTransition(QStringLiteral("a"), 20, sources));
            Result<Id> right = t.splitClip(QStringLiteral("a"), 50);
            QVERIFY(right);
            QCOMPARE(t.tracks()[0].transitions.front().fromClip, *right);
            QVERIFY(t.validate(sources));
        }
        {
            // Removing either clip removes it; ripple edits elsewhere keep it.
            Timeline t = timelineWithCut();
            QVERIFY(t.addTransition(QStringLiteral("a"), 20, sources));
            QVERIFY(t.removeClip(QStringLiteral("b")));
            QVERIFY(t.tracks()[0].transitions.empty());
        }
        {
            Timeline t = timelineWithCut();
            QVERIFY(!t.moveClip(QStringLiteral("a"), QStringLiteral("v1"), 40, sources));
            (void)t.insertClip(QStringLiteral("v1"),
                               makeClip(QStringLiteral("c"), kVideoAsset, 200, 0, 10), sources);
            QVERIFY(t.moveClip(QStringLiteral("c"), QStringLiteral("v1"), 300, sources));
            QVERIFY(t.moveClip(QStringLiteral("a"), QStringLiteral("v1"), 0, sources));
            QVERIFY(t.addTransition(QStringLiteral("a"), 20, sources));
            QVERIFY(t.rippleRemoveClip(QStringLiteral("c")));
            QCOMPARE(t.tracks()[0].transitions.size(), std::size_t{1});
        }
    }

    void transitionsAtBothEndsOfAClipMayNotOverlap()
    {
        Timeline t = timelineWithCut(); // "b" is 100 frames long
        const SourceLookup sources = testSources();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("c"), kVideoAsset, 200, 100, 50), sources);
        QVERIFY(t.addTransition(QStringLiteral("a"), 100, sources)); // 50 frames into "b"
        // 50 of the 100 frames of "b" are left for a second transition before the next cut.
        QCOMPARE(t.maxTransitionDuration(QStringLiteral("b"), sources), FrameCount{100});
        QCOMPARE(t.addTransition(QStringLiteral("b"), 102, sources).error().code,
                 ErrorCode::OutOfRange);
        QVERIFY(t.addTransition(QStringLiteral("b"), 100, sources));
        QVERIFY(t.validate(sources));
        // Transitions are kept in timeline order.
        QCOMPARE(t.tracks()[0].transitions[0].fromClip, QStringLiteral("a"));
        QCOMPARE(t.tracks()[0].transitions[1].fromClip, QStringLiteral("b"));
    }

    void lockedTracksRejectTransitionEdits()
    {
        Timeline t = timelineWithCut();
        const SourceLookup sources = testSources();
        Result<Id> id = t.addTransition(QStringLiteral("a"), 20, sources);
        QVERIFY(id);
        QVERIFY(t.setTrackLocked(QStringLiteral("v1"), true));
        QVERIFY(!t.setTransitionDuration(*id, 30, sources));
        QVERIFY(!t.removeTransition(*id));
        QVERIFY(!t.addTransition(QStringLiteral("a"), 20, sources));
    }

    void validateChecksTransitions()
    {
        Timeline t = timelineWithCut();
        const SourceLookup sources = testSources();
        QVERIFY(t.addTransition(QStringLiteral("a"), 20, sources));
        std::vector<Track> tracks = t.tracks();
        tracks[0].clips[1].start = 110; // no longer touching
        tracks[0].clips[1].id = QStringLiteral("b");
        Timeline corrupted;
        corrupted.restoreTracks(tracks);
        QCOMPARE(corrupted.validate(sources).error().code, ErrorCode::InvalidDocument);
        tracks = t.tracks();
        tracks[0].transitions.front().toClip = QStringLiteral("missing");
        corrupted.restoreTracks(tracks);
        QVERIFY(!corrupted.validate(sources));
        tracks = t.tracks();
        tracks[0].transitions.front().id = QStringLiteral("a"); // clashes with a clip id
        corrupted.restoreTracks(tracks);
        QVERIFY(!corrupted.validate(sources));
    }

    void mutationsRejectCrossEntityIdsAtomically()
    {
        Timeline timeline = timelineWithCut();
        QVERIFY(timeline.addTransition(QStringLiteral("a"), 10, testSources(),
                                       QStringLiteral("dissolve")));
        const Timeline original = timeline;
        for (const Id& id :
             {QStringLiteral("v2"), QStringLiteral("a"), QStringLiteral("dissolve")}) {
            QVERIFY(!timeline.insertClip(QStringLiteral("v2"), makeClip(id, kStillAsset, 0, 0, 10),
                                         testSources()));
            QVERIFY(!timeline.splitClip(QStringLiteral("a"), 40, id));
            QCOMPARE(timeline, original);
        }

        Timeline plain = timelineWithCut();
        const Timeline before = plain;
        QVERIFY(!plain.addTransition(QStringLiteral("a"), 10, testSources(), QStringLiteral("v2")));
        QCOMPARE(plain, before);
        QVERIFY(timeline.validate(testSources()));
    }

    void trackInsertionValidatesTransitionGeometry()
    {
        Timeline timeline = makeTimeline();
        Track track;
        track.id = QStringLiteral("extra");
        track.name = QStringLiteral("Extra");
        track.clips = {makeClip(QStringLiteral("x"), kVideoAsset, 0, 50, 100),
                       makeClip(QStringLiteral("y"), kVideoAsset, 100, 50, 100)};
        track.transitions = {
            {QStringLiteral("fade"), QStringLiteral("x"), QStringLiteral("missing"), 10}};
        const Timeline before = timeline;
        QVERIFY(!timeline.insertTrack(track));
        QCOMPARE(timeline, before);
        track.transitions.front().toClip = QStringLiteral("y");
        track.transitions.front().duration = std::numeric_limits<FrameCount>::max();
        QVERIFY(!timeline.insertTrack(track));
        QCOMPARE(timeline, before);
        track.transitions.front().duration = 10;
        QVERIFY(timeline.insertTrack(track));
        QVERIFY(timeline.validate(testSources()));
    }

    void neighbouringInvalidTransitionCannotOverflowDuringValidation()
    {
        Timeline timeline = timelineWithCut();
        QVERIFY(timeline.insertClip(QStringLiteral("v1"),
                                    makeClip(QStringLiteral("c"), kVideoAsset, 200, 50, 50),
                                    testSources()));
        QVERIFY(
            timeline.addTransition(QStringLiteral("a"), 10, testSources(), QStringLiteral("ab")));
        QVERIFY(
            timeline.addTransition(QStringLiteral("b"), 10, testSources(), QStringLiteral("bc")));
        auto tracks = timeline.tracks();
        tracks.front().transitions.back().duration = std::numeric_limits<FrameCount>::min();
        timeline.restoreTracks(tracks);
        QVERIFY(!timeline.validate(testSources()));
        tracks.front().transitions.back().duration = std::numeric_limits<FrameCount>::max();
        timeline.restoreTracks(tracks);
        QVERIFY(!timeline.validate(testSources()));
    }

    void rangeLookupMatchesLinearReferenceAcrossDenseTrack()
    {
        Timeline timeline = makeTimeline();
        const Id trackId = QStringLiteral("v1");
        for (int i = 0; i < 200; ++i) {
            const FrameCount start = static_cast<FrameCount>(i) * 13;
            QVERIFY(timeline.insertClip(
                trackId, makeClip(QStringLiteral("clip-%1").arg(i), kStillAsset, start, 0, 7),
                testSources()));
        }
        const auto& clips = timeline.track(trackId)->clips;
        const auto check = [&](FrameCount start, FrameCount length, const Id& ignored) {
            const bool expected = std::none_of(clips.begin(), clips.end(), [&](const Clip& c) {
                return c.id != ignored && c.start < start + length && start < c.end();
            });
            QCOMPARE(timeline.isRangeFree(trackId, start, length, ignored), expected);
        };
        for (FrameCount start = 0; start < 2700; start += 3) {
            for (FrameCount length : {FrameCount{1}, FrameCount{7}, FrameCount{35}}) {
                check(start, length, {});
                check(start, length, QStringLiteral("clip-%1").arg(start / 13));
            }
        }
        QVERIFY(timeline.isRangeFree(trackId, kMaxTimelineFrames - 1, 1));
    }

    void snappingHandlesFullSignedRangeAndStableTieBreak()
    {
        const auto min = std::numeric_limits<FrameCount>::min();
        const auto max = std::numeric_limits<FrameCount>::max();
        QVERIFY(!snapToNearest(min, max, {max}));
        QVERIFY(!snapToNearest(max, max, {min}));
        QVERIFY(!snapToNearest(min, max, {0}));
        QCOMPARE(*snapToNearest(min, max, {-1}), FrameCount{-1});
        QCOMPARE(*snapToNearest(max, max, {0}), FrameCount{0});
        QCOMPARE(*snapToNearest(0, max, {min, max}), max);
        QCOMPARE(*snapToNearest(5, 5, {0, 10}), FrameCount{10});
        QCOMPARE(*snapToNearest(10, 0, {0, 10}), FrameCount{10});
        QVERIFY(!snapToNearest(5, 4, {0, 10}));
        QVERIFY(!snapToNearest(0, -1, {0}));
    }

    void editPointsAndSnapping()
    {
        Timeline t = makeTimeline();
        (void)t.insertClip(QStringLiteral("v1"),
                           makeClip(QStringLiteral("a"), kVideoAsset, 10, 0, 50), testSources());
        (void)t.insertClip(QStringLiteral("v2"),
                           makeClip(QStringLiteral("b"), kVideoAsset, 100, 0, 20), testSources());
        const std::vector<FrameCount> points = t.editPoints();
        QCOMPARE(points, (std::vector<FrameCount>{0, 10, 60, 100, 120}));
        QCOMPARE(t.editPoints(QStringLiteral("b")), (std::vector<FrameCount>{0, 10, 60}));
        QCOMPARE(*snapToNearest(63, 5, points), FrameCount{60});
        QCOMPARE(*snapToNearest(97, 5, points), FrameCount{100});
        QVERIFY(!snapToNearest(80, 5, points).has_value());
        QCOMPARE(*snapToNearest(-3, 5, points), FrameCount{0});
        QVERIFY(!snapToNearest(50, 5, {}).has_value());
        QVERIFY(t.usesAsset(kVideoAsset));
        QCOMPARE(t.clipsUsingAsset(kVideoAsset).size(), size_t{2});
    }
};

QTEST_GUILESS_MAIN(TimelineTest)
#include "tst_timeline.moc"
