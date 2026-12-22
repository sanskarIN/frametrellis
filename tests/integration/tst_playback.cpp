// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "engine/mlt_runtime.h"
#include "media/media_probe.h"
#include "media_fixtures.h"
#include "playback/playback_engine.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <limits>

using namespace ft;
using namespace ft::testing;

class PlaybackTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString m_video;

    Project project()
    {
        ProjectSettings settings;
        settings.width = 160;
        settings.height = 90;
        settings.frameRate = *FrameRate::create(25, 1);
        Project p = Project::createNew(QStringLiteral("Playback"), settings);
        Result<MediaAsset> video = media::createAsset(m_video);
        if (!video) {
            return p;
        }
        (void)p.addAsset(*video);
        Clip c;
        c.id = createId();
        c.assetId = video->id;
        c.duration = 75; // red, green, blue seconds
        (void)p.timeline().insertClip(p.timeline().tracks()[0].id, c, p.sourceLookup());
        return p;
    }

    static QImage waitForFrameAt(QSignalSpy& spy, FrameCount position)
    {
        for (int attempt = 0; attempt < 50; ++attempt) {
            for (const QList<QVariant>& args : std::as_const(spy)) {
                if (args.at(1).value<FrameCount>() == position) {
                    return args.at(0).value<QImage>();
                }
            }
            spy.wait(200);
        }
        return {};
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        QVERIFY(engine::MltRuntime::initialize());
        m_video = makeVideo(m_dir.path(), QStringLiteral("rgb.mp4"));
        QVERIFY(!m_video.isEmpty());
    }

    void seekRendersTheRequestedFrame()
    {
        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        QSignalSpy duration(&engine, &playback::PlaybackEngine::durationChanged);
        engine.setMaximumPreviewSize(QSize(160, 90));
        engine.setProject(project());
        QVERIFY(duration.wait(5000) || engine.duration() == 75);
        QCOMPARE(engine.duration(), FrameCount{75});
        engine.seek(30);
        const QImage green = waitForFrameAt(frames, 30);
        QVERIFY(!green.isNull());
        QCOMPARE(green.size(), QSize(160, 90));
        QVERIFY(isCloseTo(averageColor(green), Qt::green));
        engine.seek(60);
        QVERIFY(isCloseTo(averageColor(waitForFrameAt(frames, 60)), Qt::blue));
        // Out-of-range seeks clamp to the last frame.
        engine.seek(10'000);
        QVERIFY(!waitForFrameAt(frames, 74).isNull());
        QCOMPARE(engine.position(), FrameCount{74});
        engine.step(-4);
        QVERIFY(!waitForFrameAt(frames, 70).isNull());
    }

    void aQueuedFrameCannotUndoANewerSeekOrProjectEdit()
    {
        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        engine.setAudioEnabled(false);
        engine.setMaximumPreviewSize(QSize(160, 90));
        Project p = project();
        const Id clipId = p.timeline().tracks()[0].clips[0].id;
        QVERIFY(p.timeline().trimClipEnd(clipId, 50, p.sourceLookup()));
        engine.setProject(p);
        QVERIFY(!waitForFrameAt(frames, 0).isNull());
        // Leave a rendered frame queued for delivery without dispatching GUI events.
        const auto queueFrame = [&](FrameCount target) {
            const qint64 before = engine.renderedFrameCount();
            engine.seek(target);
            QElapsedTimer timer;
            timer.start();
            while (engine.renderedFrameCount() == before && timer.elapsed() < 3000) {
                QThread::msleep(1);
            }
            QThread::msleep(10);
            return engine.renderedFrameCount() > before;
        };
        QVERIFY(queueFrame(10));
        frames.clear();
        engine.seek(40);
        QCoreApplication::sendPostedEvents(&engine, QEvent::MetaCall);
        const QImage green = waitForFrameAt(frames, 40);
        QVERIFY(!green.isNull());
        QVERIFY(isCloseTo(averageColor(green), Qt::green));
        for (const QList<QVariant>& args : std::as_const(frames)) {
            QCOMPARE(args.at(1).value<FrameCount>(), FrameCount{40});
        }
        QCOMPARE(engine.position(), FrameCount{40});
        QVERIFY(queueFrame(15));
        const Clip original = p.timeline().tracks()[0].clips[0];
        // Change source time at the same timeline position: the old red image is stale.
        QVERIFY(p.timeline().slipClip(original.id, 25, p.sourceLookup()));
        frames.clear();
        engine.setProject(p);
        QCoreApplication::sendPostedEvents(&engine, QEvent::MetaCall);
        const QImage updated = waitForFrameAt(frames, 15);
        QVERIFY(!updated.isNull());
        QVERIFY(isCloseTo(averageColor(updated), Qt::green));
        for (const QList<QVariant>& args : std::as_const(frames)) {
            QVERIFY(isCloseTo(averageColor(args.at(0).value<QImage>()), Qt::green));
        }
    }

    void previewSizeIsBounded()
    {
        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        engine.setMaximumPreviewSize(QSize(80, 80));
        engine.setProject(project());
        engine.seek(0);
        const QImage frame = waitForFrameAt(frames, 0);
        QCOMPARE(frame.size(), QSize(80, 46));
    }

    void invalidPreviewVolumeDoesNotPoisonPlayback()
    {
        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        engine.setMaximumPreviewSize(QSize(160, 90));
        engine.setProject(project());
        engine.seek(10);
        QVERIFY(!waitForFrameAt(frames, 10).isNull());
        frames.clear();

        // These must not reach the float-to-PCM conversion. A native audio
        // output (when available) is exercised under the sanitizer CI job.
        engine.setVolume(0.75);
        engine.setVolume(std::numeric_limits<double>::quiet_NaN());
        engine.setVolume(std::numeric_limits<double>::infinity());
        engine.setVolume(-std::numeric_limits<double>::infinity());
        engine.play();
        QVERIFY(QTest::qWaitFor([&] { return engine.position() >= 20; }, 8'000));
        engine.pause();
        QVERIFY(!frames.isEmpty());
    }

    void extremePreviewViewportCannotAllocateOversizedDecoderFrames()
    {
        // A high-resolution project is valid, but DPI/layout code must not
        // request a full-resolution interactive decoder by passing INT_MAX.
        Project highResolution = project();
        ProjectSettings settings = highResolution.settings();
        settings.width = 2560;
        settings.height = 1440;
        QVERIFY(highResolution.setSettings(settings));

        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        engine.setMaximumPreviewSize(
            QSize(std::numeric_limits<int>::max(), std::numeric_limits<int>::max()));
        engine.setProject(highResolution);
        engine.seek(0);
        const QImage bounded = waitForFrameAt(frames, 0);
        QVERIFY(!bounded.isNull());
        QCOMPARE(bounded.size(), QSize(1920, 1080));
    }

    void playsInRealTimeAndStopsAtTheEnd()
    {
        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        QSignalSpy playing(&engine, &playback::PlaybackEngine::playingChanged);
        engine.setMaximumPreviewSize(QSize(160, 90));
        engine.setProject(project());
        engine.seek(25);
        QVERIFY(!waitForFrameAt(frames, 25).isNull());
        QElapsedTimer timer;
        timer.start();
        engine.play();
        QVERIFY(playing.wait(3000));
        QVERIFY(playing.first().at(0).toBool());
        // 50 frames at 25 fps take about two seconds, then playback stops by itself.
        QVERIFY(QTest::qWaitFor([&] { return !engine.isPlaying(); }, 10'000));
        const qint64 elapsed = timer.elapsed();
        QVERIFY2(elapsed >= 1500 && elapsed < 6000, qPrintable(QString::number(elapsed)));
        QTest::qWait(100);
        QVERIFY(engine.position() >= 70);
        QVERIFY(engine.renderedFrameCount() >= 50);
        QVERIFY(engine.deliveredFrameCount() >= 10);
        QVERIFY(!playing.last().at(0).toBool());
    }

    void loopPreviewRestartsAndCanBeDisabledDuringPlayback()
    {
        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        engine.setAudioEnabled(false); // Deterministic wall-clock preview on CI runners.
        engine.setMaximumPreviewSize(QSize(160, 90));
        engine.setProject(project());
        engine.seek(68);
        QVERIFY(!waitForFrameAt(frames, 68).isNull());
        frames.clear();

        engine.setLoopEnabled(true);
        engine.play();
        const auto restarted = [&] {
            // GUI frame delivery coalesces pending pictures when a busy CI host
            // blocks the event loop. It may therefore skip showing frames 0..2
            // even though the worker correctly wrapped from frame 74 to zero.
            // Any frame in the first second (at 25 fps) proves a wrap from
            // our starting position of frame 68, without depending on the
            // first three GUI notifications arriving before coalescing.
            if (engine.position() < 25) {
                return true;
            }
            for (const QList<QVariant>& args : std::as_const(frames)) {
                if (args.at(1).value<FrameCount>() < 25) {
                    return true;
                }
            }
            return false;
        };
        QVERIFY2(QTest::qWaitFor(restarted, 10'000),
                 "Loop preview did not return to the start of the sequence.");
        QVERIFY(engine.isPlaying());

        // Turning loop off must restore the default stop-at-end behavior without
        // interrupting the current pass or affecting the project.
        engine.setLoopEnabled(false);
        QVERIFY(QTest::qWaitFor([&] { return !engine.isPlaying(); }, 7000));
        QVERIFY(engine.position() >= 70);
    }

    void singleFrameLoopStillHonoursProjectFrameRate()
    {
        Project p = project();
        const Id id = p.timeline().tracks()[0].clips.front().id;
        QVERIFY(p.timeline().trimClipEnd(id, 1, p.sourceLookup()));
        QCOMPARE(p.timeline().duration(), FrameCount{1});

        playback::PlaybackEngine engine;
        engine.setAudioEnabled(false);
        engine.setMaximumPreviewSize(QSize(160, 90));
        engine.setProject(p);
        engine.setLoopEnabled(true);
        engine.play();
        QVERIFY(QTest::qWaitFor([&] { return engine.isPlaying(); }, 2000));
        QTest::qWait(400);
        QVERIFY(engine.isPlaying());
        // At 25 fps, 400 ms should render around ten frames, not hundreds.
        QVERIFY2(engine.renderedFrameCount() < 30,
                 "A single-frame preview loop is rendering without frame pacing.");
        engine.pause();
        QVERIFY(QTest::qWaitFor([&] { return !engine.isPlaying(); }, 2000));
    }

    void pauseStopsAdvancing()
    {
        playback::PlaybackEngine engine;
        engine.setMaximumPreviewSize(QSize(160, 90));
        engine.setProject(project());
        engine.seek(0);
        engine.play();
        QTest::qWait(400);
        engine.pause();
        QVERIFY(QTest::qWaitFor([&] { return !engine.isPlaying(); }, 2000));
        const FrameCount stoppedAt = engine.position();
        QTest::qWait(400);
        QCOMPARE(engine.position(), stoppedAt);
        QVERIFY(stoppedAt > 0 && stoppedAt < 75);
    }

    void pauseKeepsThePublishedPositionWithAFrameInFlight()
    {
        playback::PlaybackEngine engine;
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        engine.setAudioEnabled(false);
        engine.setMaximumPreviewSize(QSize(160, 90));
        engine.setProject(project());
        engine.seek(10);
        QVERIFY(!waitForFrameAt(frames, 10).isNull());
        const qint64 before = engine.renderedFrameCount();
        engine.play();
        // Do not dispatch GUI events. The first playing frame publishes immediately;
        // the next renders ahead and waits for its wall-clock deadline.
        QElapsedTimer timer;
        timer.start();
        while (engine.renderedFrameCount() < before + 2 && timer.elapsed() < 3000)
            QThread::msleep(1);
        QVERIFY(engine.renderedFrameCount() >= before + 2);
        const FrameCount published = engine.position();
        engine.pause();
        QVERIFY(QTest::qWaitFor([&] { return !engine.isPlaying(); }, 2000));
        QTest::qWait(100);
        QCOMPARE(engine.position(), published);
        QVERIFY(!waitForFrameAt(frames, published).isNull());
    }

    void projectUpdatesDuringPlayback()
    {
        playback::PlaybackEngine engine;
        QSignalSpy durations(&engine, &playback::PlaybackEngine::durationChanged);
        engine.setMaximumPreviewSize(QSize(160, 90));
        Project p = project();
        engine.setProject(p);
        engine.play();
        QTest::qWait(200);
        Clip extra = p.timeline().tracks()[0].clips[0];
        extra.id = createId();
        extra.start = 100;
        extra.duration = 20;
        QVERIFY(p.timeline().insertClip(p.timeline().tracks()[0].id, extra, p.sourceLookup()));
        engine.setProject(p);
        QVERIFY(QTest::qWaitFor([&] { return engine.duration() == 120; }, 5000));
        engine.pause();
    }

    void failedGraphClearsVisibleFrameAndResetsTransport()
    {
        playback::PlaybackEngine engine;
        engine.setAudioEnabled(false);
        QSignalSpy frames(&engine, &playback::PlaybackEngine::frameReady);
        QSignalSpy errors(&engine, &playback::PlaybackEngine::errorOccurred);
        QSignalSpy positions(&engine, &playback::PlaybackEngine::positionChanged);
        const Project ready = project();
        QVERIFY(!ready.timeline().tracks()[0].clips.empty());
        engine.setProject(ready);
        engine.seek(30);
        const QImage green = waitForFrameAt(frames, 30);
        QVERIFY(!green.isNull());
        QVERIFY(isCloseTo(averageColor(green), Qt::green));
        QCOMPARE(engine.position(), FrameCount{30});
        QCOMPARE(engine.duration(), FrameCount{75});

        // Inject an out-of-range in-memory snapshot through the history restoration
        // API. Normal timeline edits reject this value. The native builder rejects
        // it before creating a graph, without platform-specific broken media.
        Project overlong = ready;
        auto tracks = overlong.timeline().tracks();
        tracks[0].clips[0].start = std::numeric_limits<int>::max() / 2;
        overlong.timeline().restoreTracks(std::move(tracks));
        QVERIFY(overlong.timeline().duration() > std::numeric_limits<int>::max() / 2);
        frames.clear();
        engine.setProject(overlong);
        // Wait on worker state without dispatching the previously queued frame, then
        // supersede its generation with a seek while the graph is unavailable.
        QElapsedTimer wait;
        wait.start();
        while (engine.duration() != 0 && wait.elapsed() < 5000) {
            QTest::qSleep(2);
        }
        QCOMPARE(engine.duration(), FrameCount{0});
        engine.seek(300);
        QTRY_COMPARE(errors.count(), 1);
        QTRY_VERIFY(engine.currentFrame().isNull());
        QCOMPARE(engine.duration(), FrameCount{0});
        QCOMPARE(engine.position(), FrameCount{0});
        QVERIFY(!engine.isPlaying());
        QVERIFY(!frames.isEmpty());
        QVERIFY(frames.last().at(0).value<QImage>().isNull());
        QVERIFY(!positions.isEmpty());
        QCOMPARE(positions.last().at(0).value<FrameCount>(), FrameCount{0});

        frames.clear();
        engine.setProject(ready);
        engine.seek(60);
        const QImage blue = waitForFrameAt(frames, 60);
        QVERIFY(!blue.isNull());
        QVERIFY(isCloseTo(averageColor(blue), Qt::blue));
        QCOMPARE(engine.duration(), FrameCount{75});
        QCOMPARE(errors.count(), 1);

        frames.clear();
        engine.clearProject();
        QTRY_VERIFY(engine.currentFrame().isNull());
        QCOMPARE(engine.duration(), FrameCount{0});
        QCOMPARE(engine.position(), FrameCount{0});
        QCOMPARE(frames.count(), 1);
        QVERIFY(frames.last().at(0).value<QImage>().isNull());
    }

    void initialUnavailableGraphDoesNotAnnounceUnchangedDuration()
    {
        playback::PlaybackEngine engine;
        QSignalSpy durations(&engine, &playback::PlaybackEngine::durationChanged);
        QSignalSpy errors(&engine, &playback::PlaybackEngine::errorOccurred);
        engine.setMaximumPreviewSize(QSize(160, 90));
        const Project ready = project();
        auto tracks = ready.timeline().tracks();
        QVERIFY(!tracks[0].clips.empty());
        tracks[0].clips[0].start = std::numeric_limits<int>::max() / 2;
        Project overlong = ready;
        overlong.timeline().restoreTracks(std::move(tracks));
        engine.setProject(overlong);
        // A real worker error makes this an ordered check without a fixed
        // sleep. The model was already at zero before either rebuild request.
        QTRY_COMPARE(errors.size(), 1);
        QCOMPARE(engine.duration(), FrameCount{0});
        QCOMPARE(durations.size(), 0);

        engine.setProject(ready);
        QTRY_COMPARE(durations.size(), 1);
        QCOMPARE(durations.at(0).at(0).value<FrameCount>(), FrameCount{75});
        engine.clearProject();
        QTRY_COMPARE(durations.size(), 2);
        QCOMPARE(durations.at(1).at(0).value<FrameCount>(), FrameCount{0});
    }

    void emptyAndClearedProjects()
    {
        playback::PlaybackEngine engine;
        engine.setProject(Project::createNew(QStringLiteral("Empty"), ProjectSettings{}));
        engine.setLoopEnabled(true); // An empty sequence must never spin on a loop.
        engine.play();
        QTest::qWait(200);
        QVERIFY(!engine.isPlaying());
        QCOMPARE(engine.duration(), FrameCount{0});
        engine.clearProject();
        engine.seek(5);
        QTest::qWait(100);
        QCOMPARE(engine.position(), FrameCount{0});
    }

    void cleanupTestCase() { engine::MltRuntime::shutdown(); }
};

QTEST_GUILESS_MAIN(PlaybackTest)
#include "tst_playback.moc"
