// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors

#include "core/ids.h"
#include "editing/marker_edits.h"
#include "editing/timeline_edits.h"
#include "engine/mlt_runtime.h"
#include "media/media_probe.h"
#include "media_fixtures.h"
#include "project/project_serializer.h"
#include "ui/export_controller.h"
#include "ui/project_controller.h"

#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace ft;

class ExportAutosaveTest : public QObject
{
    Q_OBJECT
private:
    QTemporaryDir m_dir;

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("FrameTrellisTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_export_autosave"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dir.path());
        QVERIFY(engine::MltRuntime::initialize());
    }

    void capturesLastUnsavedEditBeforeHelperStarts()
    {
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project original = Project::createNew(QStringLiteral("Export recovery"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("recovery-still.png"), Qt::green, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(original.addAsset(*asset));
        Clip clip;
        clip.id = createId();
        clip.assetId = asset->id;
        clip.duration = 25;
        QVERIFY(original.timeline().insertClip(original.timeline().tracks()[0].id, clip,
                                               original.sourceLookup()));
        const QString projectPath = m_dir.filePath(QStringLiteral("before-export.ftproj"));
        QVERIFY(project_format::saveToFile(original, projectPath));

        ui::ProjectController project;
        QVERIFY(project.openProject(projectPath));
        // This new cue must survive even if the editor dies before the 60-second timer.
        QVERIFY(project.execute(
            edits::addMarker({createId(), 0, QStringLiteral("Last edit before render")})));
        QVERIFY(project.isModified());
        const QString autosave = QDir(ui::ProjectController::autosaveDirectory())
                                     .filePath(project.project().id() + QStringLiteral(".ftproj"));
        QVERIFY(!QFileInfo::exists(autosave));

        ui::ExportController exporter(&project, QStringLiteral(FT_RENDER_HELPER));
        const QVariantMap options{
            {QStringLiteral("presetId"), QStringLiteral("draft")},
            {QStringLiteral("outputPath"), m_dir.filePath(QStringLiteral("result.mp4"))},
            {QStringLiteral("speedPreset"), QStringLiteral("ultrafast")},
            {QStringLiteral("includeAudio"), false}};
        QSignalSpy completed(&exporter, &ui::ExportController::finished);
        QVERIFY(exporter.start(options));
        QVERIFY2(QFileInfo::exists(autosave),
                 "Starting an export failed to persist the most recent unsaved edit.");
        const Result<Project> backup = project_format::loadFromFile(autosave);
        QVERIFY(backup);
        QCOMPARE(backup->markers().size(), size_t{1});
        QCOMPARE(backup->markers().front().label, QStringLiteral("Last edit before render"));
        QVERIFY(completed.count() > 0 || completed.wait(60'000));
        QVERIFY2(completed.first().at(0).toBool(), qPrintable(completed.first().at(1).toString()));
        // The recovery snapshot must not silently mark the project as saved.
        QVERIFY(project.isModified());
        project.removeOwnAutosave();
    }

    void singleExportRefusesLateDestinationUnlessExplicitlyConfirmed()
    {
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project original = Project::createNew(QStringLiteral("Overwrite consent"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("overwrite-consent.png"), Qt::green, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(original.addAsset(*asset));
        Clip clip;
        clip.id = createId();
        clip.assetId = asset->id;
        clip.duration = 25;
        QVERIFY(original.timeline().insertClip(original.timeline().tracks()[0].id, clip,
                                               original.sourceLookup()));
        const QString projectPath = m_dir.filePath(QStringLiteral("overwrite-consent.ftproj"));
        QVERIFY(project_format::saveToFile(original, projectPath));

        ui::ProjectController project;
        QVERIFY(project.openProject(projectPath));
        ui::ExportController exporter(&project, QStringLiteral(FT_RENDER_HELPER));
        const QString output = m_dir.filePath(QStringLiteral("overwrite-consent.mp4"));
        const QByteArray existing("A file created by another writer");
        const QVariantMap options{{QStringLiteral("presetId"), QStringLiteral("draft")},
                                  {QStringLiteral("outputPath"), output},
                                  {QStringLiteral("speedPreset"), QStringLiteral("ultrafast")},
                                  {QStringLiteral("includeAudio"), false}};
        QVERIFY(!QFileInfo::exists(output));
        QCOMPARE(exporter.validate(options), QString());

        bool attempted = false;
        bool created = false;
        const auto racingWriter =
            connect(&exporter, &ui::ExportController::stateChanged, &exporter, [&] {
                // Starting is emitted after editor validation but before launching the helper.
                if (!attempted && exporter.state() == QLatin1String("starting")) {
                    attempted = true;
                    QFile file(output);
                    created = file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
                              file.write(existing) == existing.size() && file.flush();
                }
            });
        QSignalSpy finished(&exporter, &ui::ExportController::finished);
        QVERIFY(exporter.start(options));
        disconnect(racingWriter);
        QVERIFY(created);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 60'000);
        QVERIFY(!finished.first().at(0).toBool());
        QVERIFY(exporter.errorMessage().contains(QStringLiteral("already exists")));
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), existing);
        file.close();

        // Retry through the explicit path used by the Replace button. This
        // must still publish a real MP4, not simply refuse all overwrites.
        finished.clear();
        QVERIFY(exporter.startReplacing(options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 60'000);
        QVERIFY2(finished.first().at(0).toBool(), qPrintable(finished.first().at(1).toString()));
        const auto result = media::probeMedia(output);
        QVERIFY(result);
        QVERIFY(result->hasVideo);
        project.removeOwnAutosave();
    }

    void malformedQualityInputCannotSilentlyEnableLosslessExport()
    {
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project original = Project::createNew(QStringLiteral("Quality input validation"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("invalid-quality-still.png"), Qt::cyan, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(original.addAsset(*asset));
        Clip clip;
        clip.id = createId();
        clip.assetId = asset->id;
        clip.duration = 25;
        QVERIFY(original.timeline().insertClip(original.timeline().tracks()[0].id, clip,
                                               original.sourceLookup()));
        const QString projectPath = m_dir.filePath(QStringLiteral("quality-input.ftproj"));
        QVERIFY(project_format::saveToFile(original, projectPath));
        ui::ProjectController project;
        QVERIFY(project.openProject(projectPath));
        ui::ExportController exporter(&project, QStringLiteral(FT_RENDER_HELPER));

        QVariantMap settings{
            {QStringLiteral("presetId"), QStringLiteral("match")},
            {QStringLiteral("outputPath"), m_dir.filePath(QStringLiteral("validated-quality.mp4"))},
            {QStringLiteral("crf"), 20},
            {QStringLiteral("audioBitrateKbps"), 192}};
        QCOMPARE(exporter.validate(settings), QString());
        // Genuine user-selected lossless quality (CRF 0) remains supported.
        settings[QStringLiteral("crf")] = 0;
        QCOMPARE(exporter.validate(settings), QString());

        for (const QString& badQuality :
             {QStringLiteral(""), QStringLiteral("invalid"), QStringLiteral("20.5"),
              QStringLiteral("999999999999999999999")}) {
            settings[QStringLiteral("crf")] = badQuality;
            QVERIFY2(!exporter.validate(settings).isEmpty(), qPrintable(badQuality));
        }
        settings[QStringLiteral("crf")] = 18.5;
        QVERIFY(!exporter.validate(settings).isEmpty());
        settings[QStringLiteral("crf")] = 20;
        settings[QStringLiteral("audioBitrateKbps")] = QStringLiteral("not-a-bitrate");
        QVERIFY(!exporter.validate(settings).isEmpty());
        settings[QStringLiteral("audioBitrateKbps")] = 192;
        QCOMPARE(exporter.validate(settings), QString());

        // Unknown presets used to silently fall back to default quality.
        const QVariantMap validSettings = settings;
        QSignalSpy finished(&exporter, &ui::ExportController::finished);
        settings[QStringLiteral("presetId")] = QStringLiteral("unknown");
        QVERIFY(!exporter.validate(settings).isEmpty());
        QVERIFY(!exporter.start(settings));
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.last().at(0).toBool());
        QVERIFY(!exporter.busy());

        // Only true boolean values are accepted, not permissive QVariant
        // conversions which can silently enable audio or change resolution.
        for (const QString& key :
             {QStringLiteral("includeAudio"), QStringLiteral("avoidUpscaling")}) {
            for (const QVariant& invalid :
                 {QVariant(QStringLiteral("maybe")), QVariant(QStringLiteral("false")), QVariant(0),
                  QVariant(1), QVariant()}) {
                settings = validSettings;
                settings[key] = invalid;
                QVERIFY(!exporter.validate(settings).isEmpty());
                QVERIFY(!exporter.start(settings));
                QVERIFY(!finished.last().at(0).toBool());
                QVERIFY(!exporter.busy());
            }
            settings = validSettings;
            settings[key] = false;
            QCOMPARE(exporter.validate(settings), QString());
            settings[key] = true;
            QCOMPARE(exporter.validate(settings), QString());
        }
        QCOMPARE(finished.size(), 11);
        QVERIFY(!QFileInfo::exists(validSettings.value(QStringLiteral("outputPath")).toString()));
    }

    void batchPreflightRejectsDuplicatesExistingFilesAndInvalidRanges()
    {
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project original = Project::createNew(QStringLiteral("Batch safety"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("batch-safe-still.png"), Qt::blue, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(original.addAsset(*asset));
        Clip clip;
        clip.id = createId();
        clip.assetId = asset->id;
        clip.duration = 25;
        QVERIFY(original.timeline().insertClip(original.timeline().tracks()[0].id, clip,
                                               original.sourceLookup()));
        const QString projectPath = m_dir.filePath(QStringLiteral("batch-preflight.ftproj"));
        QVERIFY(project_format::saveToFile(original, projectPath));
        ui::ProjectController project;
        QVERIFY(project.openProject(projectPath));
        ui::ExportController exporter(&project, QStringLiteral(FT_RENDER_HELPER));
        QVariantMap settings{
            {QStringLiteral("presetId"), QStringLiteral("match")},
            {QStringLiteral("outputPath"), m_dir.filePath(QStringLiteral("batch-safe.mp4"))},
            {QStringLiteral("frameRate"), QStringLiteral("30")},
            {QStringLiteral("rangeStartFrame"), QStringLiteral("0")},
            {QStringLiteral("rangeEndFrame"), QStringLiteral("25")},
            {QStringLiteral("includeAudio"), false}};
        const QStringList variants{QStringLiteral("draft"), QStringLiteral("review480p")};
        QCOMPARE(exporter.validateBatch(settings, variants), QString());
        QVERIFY(!exporter.validateBatch(settings, {QStringLiteral("draft")}).isEmpty());
        QVERIFY(
            !exporter.validateBatch(settings, {QStringLiteral("draft"), QStringLiteral("draft")})
                 .isEmpty());
        QVERIFY(
            !exporter.validateBatch(settings, {QStringLiteral("draft"), QStringLiteral("unknown")})
                 .isEmpty());
        QVariantMap bad = settings;
        bad[QStringLiteral("frameRate")] = QStringLiteral("9999");
        QVERIFY(!exporter.validateBatch(bad, variants).isEmpty());
        bad = settings;
        bad[QStringLiteral("rangeStartFrame")] = QStringLiteral("25");
        QVERIFY(!exporter.validateBatch(bad, variants).isEmpty());
        bad = settings;
        bad[QStringLiteral("includeAudio")] = QStringLiteral("maybe");
        QVERIFY(!exporter.validateBatch(bad, variants).isEmpty());
        bad = settings;
        bad[QStringLiteral("presetId")] = QStringLiteral("unknown");
        QVERIFY(!exporter.validateBatch(bad, variants).isEmpty());

        const QString protectedOutput = m_dir.filePath(QStringLiteral("batch-safe-draft.mp4"));
        QFile existing(protectedOutput);
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write("keep-me"), qint64{7});
        existing.close();
        QVERIFY(!exporter.validateBatch(settings, variants).isEmpty());
        QSignalSpy notices(&exporter, &ui::ExportController::finished);
        QVERIFY(!exporter.startBatch(settings, variants));
        QCOMPARE(exporter.batchTotal(), 0);
        QCOMPARE(notices.size(), 1);
        QVERIFY(!notices.first().at(0).toBool());
        QVERIFY(existing.open(QIODevice::ReadOnly));
        QCOMPARE(existing.readAll(), QByteArray("keep-me"));
        existing.close();
        QVERIFY(existing.remove());
    }

    void batchRendersDistinctPresetsFromOneFrozenSnapshot()
    {
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project original = Project::createNew(QStringLiteral("Frozen batch"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("batch-frozen-still.png"), Qt::yellow, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(original.addAsset(*asset));
        Clip first;
        first.id = createId();
        first.assetId = asset->id;
        first.duration = 25;
        const Id trackId = original.timeline().tracks()[0].id;
        QVERIFY(original.timeline().insertClip(trackId, first, original.sourceLookup()));
        const QString projectPath = m_dir.filePath(QStringLiteral("batch-frozen.ftproj"));
        QVERIFY(project_format::saveToFile(original, projectPath));
        ui::ProjectController project;
        QVERIFY(project.openProject(projectPath));
        const QString base = m_dir.filePath(QStringLiteral("batch-two-variants.mp4"));
        const QVariantMap settings{{QStringLiteral("presetId"), QStringLiteral("match")},
                                   {QStringLiteral("outputPath"), base},
                                   {QStringLiteral("frameRate"), QStringLiteral("30")},
                                   {QStringLiteral("rangeStartFrame"), QStringLiteral("0")},
                                   {QStringLiteral("rangeEndFrame"), QStringLiteral("-1")},
                                   {QStringLiteral("includeAudio"), false}};
        const QStringList presets{QStringLiteral("draft"), QStringLiteral("review480p")};
        ui::ExportController exporter(&project, QStringLiteral(FT_RENDER_HELPER));
        QSignalSpy finished(&exporter, &ui::ExportController::finished);
        QVERIFY(exporter.startBatch(settings, presets));
        QCOMPARE(exporter.batchTotal(), 2);
        QVERIFY(exporter.batchActive());
        QVERIFY(exporter.busy());
        QVERIFY(!exporter.start(settings));
        QVERIFY(!exporter.startBatch(settings, presets));
        // Edits made during export must not be inserted into the second batch
        // variant; each helper must read the same frozen sequence at click time.
        Clip extra = first;
        extra.id = createId();
        extra.start = 25;
        QVERIFY(project.execute(edits::addClip(trackId, extra)));
        QCOMPARE(project.project().timeline().duration(), FrameCount{50});
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 120'000);
        QVERIFY2(finished.first().at(0).toBool(), qPrintable(finished.first().at(1).toString()));
        QCOMPARE(exporter.batchState(), QStringLiteral("succeeded"));
        QCOMPARE(exporter.batchCompleted(), 2);
        QCOMPARE(exporter.batchTotal(), 2);
        QCOMPARE(exporter.batchProgress(), 1.0);
        QVERIFY(!exporter.busy());
        for (const QString& id : presets) {
            const QString path =
                m_dir.filePath(QStringLiteral("batch-two-variants-") + id + QStringLiteral(".mp4"));
            QVERIFY2(QFileInfo(path).size() > 1024, qPrintable(path));
            const Result<MediaInfo> info = media::probeMedia(path);
            QVERIFY2(info, qPrintable(path));
            QVERIFY(info->hasVideo);
            QVERIFY(info->durationUs >= 900'000 && info->durationUs <= 1'200'000);
        }
        QVERIFY(!QFileInfo::exists(base));
        QCOMPARE(project.project().timeline().duration(), FrameCount{50});
        exporter.reset();
        QCOMPARE(exporter.batchTotal(), 0);
        QCOMPARE(exporter.batchState(), QStringLiteral("idle"));

        // A second destination can appear while the first item is rendering.
        // Never replace that newly created file; stop the remaining batch.
        QVariantMap late = settings;
        late[QStringLiteral("outputPath")] =
            m_dir.filePath(QStringLiteral("batch-late-destination.mp4"));
        QVERIFY(exporter.startBatch(late, presets));
        QFile competing(m_dir.filePath(QStringLiteral("batch-late-destination-review480p.mp4")));
        QVERIFY(competing.open(QIODevice::WriteOnly));
        QCOMPARE(competing.write("other-export"), qint64{12});
        competing.close();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 120'000);
        QVERIFY(!finished.last().at(0).toBool());
        QCOMPARE(exporter.batchState(), QStringLiteral("failed"));
        QCOMPARE(exporter.batchCompleted(), 1);
        // The prior render succeeded, but the second variant failed its
        // no-overwrite preflight. A usable report must describe *that* failure
        // and the pending destination, not the prior successful helper job.
        QVERIFY(exporter.copyFailureDetails());
        const QString failureReport = QGuiApplication::clipboard()->text();
        QVERIFY(failureReport.contains(QStringLiteral("FrameTrellis batch export failure")));
        QVERIFY(failureReport.contains(QStringLiteral("Completed: 1/2")));
        QVERIFY(failureReport.contains(QStringLiteral("batch-late-destination-review480p.mp4")));
        QVERIFY(failureReport.contains(QStringLiteral("Batch stopped")));
        QVERIFY(failureReport.contains(QStringLiteral("redact private paths")));
        QVERIFY(competing.open(QIODevice::ReadOnly));
        QCOMPARE(competing.readAll(), QByteArray("other-export"));
        competing.close();

        exporter.reset();
        QCOMPARE(exporter.batchTotal(), 0);
        QVariantMap cancelling = settings;
        cancelling[QStringLiteral("outputPath")] =
            m_dir.filePath(QStringLiteral("batch-cancel-next.mp4"));
        QVERIFY(exporter.startBatch(cancelling, presets));
        exporter.cancel(); // startup cancellation must also stop future variants
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 3, 120'000);
        QVERIFY(!finished.last().at(0).toBool());
        QCOMPARE(exporter.batchState(), QStringLiteral("cancelled"));
        QVERIFY(!exporter.copyFailureDetails()); // cancellation is not a reported failure
        QVERIFY(
            !QFileInfo::exists(m_dir.filePath(QStringLiteral("batch-cancel-next-review480p.mp4"))));
        QVERIFY(!exporter.busy());
    }

    void batchCancellationMustNotHideHelperFailure()
    {
        // The fixture exits with code 42 after reading the cancellation
        // command, reproducing a genuine helper failure without any media
        // encoder crash or private user footage.
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project base = Project::createNew(QStringLiteral("Batch cancel fault"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("batch-fault-still.png"), Qt::green, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(base.addAsset(*asset));
        Clip clip;
        clip.id = createId();
        clip.assetId = asset->id;
        clip.duration = 25;
        QVERIFY(
            base.timeline().insertClip(base.timeline().tracks()[0].id, clip, base.sourceLookup()));
        const QString projectPath = m_dir.filePath(QStringLiteral("batch-cancel-fault.ftproj"));
        QVERIFY(project_format::saveToFile(base, projectPath));
        ui::ProjectController project;
        QVERIFY(project.openProject(projectPath));

        ui::ExportController exporter(&project, QStringLiteral(FT_CANCEL_RENDER_HELPER));
        const QVariantMap settings{
            {QStringLiteral("presetId"), QStringLiteral("match")},
            {QStringLiteral("outputPath"), m_dir.filePath(QStringLiteral("fail-after-cancel.mp4"))},
            {QStringLiteral("includeAudio"), false}};
        const QStringList presets{QStringLiteral("draft"), QStringLiteral("review480p")};
        QSignalSpy finished(&exporter, &ui::ExportController::finished);
        QVERIFY(exporter.startBatch(settings, presets));
        QVERIFY(exporter.batchActive());
        exporter.cancel();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15'000);
        QVERIFY(!finished.first().at(0).toBool());
        QCOMPARE(exporter.batchState(), QStringLiteral("failed"));
        QCOMPARE(exporter.batchCompleted(), 0);
        QVERIFY(exporter.copyFailureDetails());
        const QString report = QGuiApplication::clipboard()->text();
        QVERIFY2(report.contains(QStringLiteral("0x0000002a")), qPrintable(report));
        QVERIFY(report.contains(QStringLiteral("Batch stopped")));
        QVERIFY(
            !QFileInfo::exists(m_dir.filePath(QStringLiteral("fail-after-cancel-review480p.mp4"))));
        QVERIFY(!exporter.busy());
    }

    void exportStatusDistinguishesPreparingAndFinalizing()
    {
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project base = Project::createNew(QStringLiteral("Export phases"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("phases.png"), Qt::green, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(base.addAsset(*asset));
        Clip clip;
        clip.id = createId();
        clip.assetId = asset->id;
        clip.duration = 40;
        QVERIFY(
            base.timeline().insertClip(base.timeline().tracks()[0].id, clip, base.sourceLookup()));
        const QString path = m_dir.filePath(QStringLiteral("phases.ftproj"));
        QVERIFY(project_format::saveToFile(base, path));
        ui::ProjectController project;
        QVERIFY(project.openProject(path));
        const Project opened = project.project();
        const QString undoLabel = project.undoText();
        ui::ExportController exporter(&project, QStringLiteral(FT_CANCEL_RENDER_HELPER));
        QVariantMap settings{
            {QStringLiteral("presetId"), QStringLiteral("match")},
            {QStringLiteral("outputPath"), m_dir.filePath(QStringLiteral("preparing-only.mp4"))},
            {QStringLiteral("includeAudio"), false}};
        QSignalSpy finished(&exporter, &ui::ExportController::finished);
        QVERIFY(exporter.start(settings));
        QTRY_COMPARE(exporter.state(), QStringLiteral("running"));
        QVERIFY(exporter.progressText().contains(QStringLiteral("Preparing media and encoder")));
        QCOMPARE(exporter.progress(), 0.0);
        exporter.cancel();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15'000);
        QCOMPARE(exporter.state(), QStringLiteral("cancelled"));
        QVERIFY(!QFileInfo::exists(settings.value(QStringLiteral("outputPath")).toString()));

        exporter.reset();
        finished.clear();
        settings[QStringLiteral("outputPath")] =
            m_dir.filePath(QStringLiteral("quiet-finalizing.mp4"));
        QVERIFY(exporter.start(settings));
        QTRY_VERIFY_WITH_TIMEOUT(
            exporter.progressText().contains(QStringLiteral("Finalizing and verifying MP4")), 5000);
        QVERIFY(exporter.busy());
        QCOMPARE(exporter.progress(), 1.0);
        QVERIFY(!QFileInfo::exists(settings.value(QStringLiteral("outputPath")).toString()));
        exporter.cancel();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15'000);
        QCOMPARE(exporter.state(), QStringLiteral("cancelled"));
        QCOMPARE(project.project(), opened);
        QCOMPARE(project.undoText(), undoLabel);
        QVERIFY(!project.isModified());
    }

    void singleExportCanCancelDuringStartingAndRetryFromFinished()
    {
        ProjectSettings profile;
        profile.width = 320;
        profile.height = 180;
        profile.frameRate = FrameRate::integer(25);
        Project base = Project::createNew(QStringLiteral("Early export cancellation"), profile);
        const auto asset = media::createAsset(testing::makeStill(
            m_dir.path(), QStringLiteral("early-cancel.png"), Qt::green, QSize(320, 180)));
        QVERIFY(asset);
        QVERIFY(base.addAsset(*asset));
        Clip clip;
        clip.id = createId();
        clip.assetId = asset->id;
        clip.duration = 40;
        QVERIFY(
            base.timeline().insertClip(base.timeline().tracks()[0].id, clip, base.sourceLookup()));
        const QString path = m_dir.filePath(QStringLiteral("early-cancel.ftproj"));
        QVERIFY(project_format::saveToFile(base, path));
        ui::ProjectController project;
        QVERIFY(project.openProject(path));
        const Project opened = project.project();
        ui::ExportController exporter(&project, QStringLiteral(FT_CANCEL_RENDER_HELPER));
        QVariantMap settings{
            {QStringLiteral("presetId"), QStringLiteral("match")},
            {QStringLiteral("outputPath"), m_dir.filePath(QStringLiteral("early-first.mp4"))},
            {QStringLiteral("includeAudio"), false}};
        QSignalSpy finished(&exporter, &ui::ExportController::finished);
        int startingCount = 0;
        bool allStartingStatesBusy = true;
        connect(&exporter, &ui::ExportController::stateChanged, &exporter, [&] {
            if (exporter.state() == QStringLiteral("starting")) {
                ++startingCount;
                allStartingStatesBusy = allStartingStatesBusy && exporter.busy();
                exporter.cancel();
            }
        });

        bool retried = false;
        bool retryStarted = false;
        connect(&exporter, &ui::ExportController::finished, &exporter, [&](bool, const QString&) {
            if (!retried) {
                retried = true;
                exporter.reset();
                settings[QStringLiteral("outputPath")] =
                    m_dir.filePath(QStringLiteral("early-retry.mp4"));
                retryStarted = exporter.start(settings);
            }
        });
        QVERIFY(exporter.start(settings));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 15'000);
        QVERIFY(retried);
        QVERIFY(retryStarted);
        QCOMPARE(startingCount, 2);
        QVERIFY(allStartingStatesBusy);
        for (const auto& completion : finished) {
            QVERIFY(!completion.at(0).toBool());
            QCOMPARE(completion.at(1).toString(), QStringLiteral("Export cancelled."));
        }
        QCOMPARE(exporter.state(), QStringLiteral("cancelled"));
        QVERIFY(!exporter.busy());
        QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("early-first.mp4"))));
        QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("early-retry.mp4"))));
        QCOMPARE(project.project(), opened);
        QVERIFY(!project.isModified());
    }

    void cleanupTestCase() { engine::MltRuntime::shutdown(); }
};

QTEST_MAIN(ExportAutosaveTest)
#include "tst_export_autosave.moc"
