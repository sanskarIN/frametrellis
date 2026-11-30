// SPDX-License-Identifier: GPL-3.0-or-later
#include "project/project_bundle.h"
#include "project/project_checkpoints.h"
#include "project/project_diff.h"
#include "project/project_serializer.h"
#include "project/timeline_review.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

using namespace ft;

namespace {

bool writeMedia(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
           file.write(bytes) == bytes.size();
}

QByteArray readMedia(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

MediaAsset imageAsset(const Id& id, const QString& path)
{
    MediaAsset asset;
    asset.id = id;
    asset.filePath = path;
    asset.name = QFileInfo(path).fileName();
    asset.info.kind = MediaKind::Image;
    asset.info.hasVideo = true;
    asset.info.width = 640;
    asset.info.height = 360;
    return asset;
}

bool addImageClip(Project& project, const Id& asset, FrameCount start)
{
    Clip clip;
    clip.id = createId();
    clip.assetId = asset;
    clip.start = start;
    clip.duration = 25;
    return project.timeline()
        .insertClip(project.timeline().tracks().front().id, clip, project.sourceLookup())
        .ok();
}

} // namespace

class ProjectWorkflowIntegrationTest : public QObject
{
    Q_OBJECT

private slots:
    void portableCopyRetainsReviewCoverageButSeparatesCheckpointIdentity()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString source = dir.filePath(QStringLiteral("source.png"));
        QVERIFY(writeMedia(source, "image contents"));
        Project project = Project::createNew(QStringLiteral("Independent review"), {});
        QVERIFY(project.addAsset(imageAsset(QStringLiteral("image"), source)));
        QVERIFY(addImageClip(project, QStringLiteral("image"), 10));
        QVERIFY(addImageClip(project, QStringLiteral("image"), 50));
        const Project before = project;

        checkpoints::Store store(dir.filePath(QStringLiteral("history")));
        const auto originalCheckpoint = store.create(project, QStringLiteral("Original cut"));
        QVERIFY(originalCheckpoint);
        const auto originalReport = timeline_review::build(project);
        QVERIFY(originalReport);
        QCOMPARE(originalReport->duration, FrameCount{75});
        QCOMPARE(originalReport->clips, 2);
        QCOMPARE(originalReport->unavailableMedia, 0);

        const auto bundle = project_bundle::create(project, dir.filePath(QStringLiteral("bundle")));
        QVERIFY(bundle);
        const auto copy = project_format::loadFromFile(bundle->projectFile);
        QVERIFY(copy);
        QVERIFY(copy->id() != project.id());
        QCOMPARE(copy->timeline(), project.timeline());
        QVERIFY(copy->relativeMediaPaths());
        const auto report = timeline_review::build(*copy);
        QVERIFY(report);
        QCOMPARE(report->projectId, copy->id());
        QCOMPARE(report->duration, originalReport->duration);
        QCOMPARE(report->pictureFrames, originalReport->pictureFrames);
        QCOMPARE(report->pictureGapFrames, originalReport->pictureGapFrames);
        QCOMPARE(report->unavailableMedia, 0);
        QCOMPARE(report->changedMedia, 0);

        const auto copyHistory = store.list(copy->id());
        QVERIFY(copyHistory);
        QVERIFY(copyHistory->entries.empty());
        QVERIFY(!store.restore(copy->id(), originalCheckpoint->id));
        QVERIFY(!project_diff::compare(project, *copy));
        const auto originalHistory = store.list(project.id());
        QVERIFY(originalHistory);
        QCOMPARE(originalHistory->entries.size(), size_t{1});
        QCOMPARE(project, before);
        QCOMPARE(readMedia(source), QByteArray("image contents"));
    }

    void checkpointRoundTripOfPortableProjectPreservesMediaResolution()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString source = dir.filePath(QStringLiteral("source.png"));
        QVERIFY(writeMedia(source, "original"));
        Project project = Project::createNew(QStringLiteral("Source"), {});
        QVERIFY(project.addAsset(imageAsset(QStringLiteral("image"), source)));
        QVERIFY(addImageClip(project, QStringLiteral("image"), 0));
        const auto bundle = project_bundle::create(project, dir.filePath(QStringLiteral("bundle")));
        QVERIFY(bundle);
        const auto saved = project_format::loadFromFile(bundle->projectFile);
        QVERIFY(saved);
        const QByteArray before = readMedia(bundle->projectFile);
        checkpoints::Store store(dir.filePath(QStringLiteral("history")));
        const auto checkpoint = store.create(*saved, QStringLiteral("First version"),
                                             bundle->projectFile);
        QVERIFY(checkpoint);
        const auto restored = store.restore(saved->id(), checkpoint->id);
        QVERIFY(restored);
        QVERIFY(restored->relativeMediaPaths());
        QCOMPARE(restored->id(), saved->id());
        QCOMPARE(restored->timeline(), saved->timeline());
        QCOMPARE(restored->media().front().filePath, saved->media().front().filePath);
        QCOMPARE(readMedia(restored->media().front().filePath), QByteArray("original"));
        const auto unchanged = project_diff::compare(*restored, *saved);
        QVERIFY(unchanged);
        QCOMPARE(unchanged->totalChanges, 0);

        Project edited = *restored;
        edited.setName(QStringLiteral("Renamed version"));
        const auto changed = project_diff::compare(*restored, edited);
        QVERIFY(changed);
        QCOMPARE(changed->totalChanges, 1);
        QCOMPARE(changed->currentName, edited.name());
        const auto report = timeline_review::build(edited);
        QVERIFY(report);
        QCOMPARE(report->projectName, edited.name());
        QCOMPARE(report->unavailableMedia, 0);
        QCOMPARE(readMedia(bundle->projectFile), before);
        const auto integrity = project_bundle::verify(bundle->directory);
        QVERIFY(integrity);
        QVERIFY(integrity->projectMatches);
        QVERIFY(integrity->problems.isEmpty());
    }

    void missingBundledMediaIsVisibleToReviewWithoutDamagingOriginal()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString source = dir.filePath(QStringLiteral("source.png"));
        QVERIFY(writeMedia(source, "source"));
        Project project = Project::createNew(QStringLiteral("Source"), {});
        QVERIFY(project.addAsset(imageAsset(QStringLiteral("image"), source)));
        QVERIFY(addImageClip(project, QStringLiteral("image"), 0));
        const auto bundle = project_bundle::create(project, dir.filePath(QStringLiteral("bundle")));
        QVERIFY(bundle);
        const auto copy = project_format::loadFromFile(bundle->projectFile);
        QVERIFY(copy);
        checkpoints::Store store(dir.filePath(QStringLiteral("history")));
        const auto checkpoint = store.create(*copy, QStringLiteral("Before missing media"));
        QVERIFY(checkpoint);
        QVERIFY(QFile::remove(copy->media().front().filePath));
        const auto verification = project_bundle::verify(bundle->directory);
        QVERIFY(verification);
        QVERIFY(verification->projectMatches);
        QCOMPARE(verification->problems.size(), qsizetype{1});
        const auto report = timeline_review::build(*copy);
        QVERIFY(report);
        QCOMPARE(report->unavailableMedia, 1);
        QCOMPARE(report->unavailableClips, 1);
        QCOMPARE(report->changedMedia, 0);
        const auto original = timeline_review::build(project);
        QVERIFY(original);
        QCOMPARE(original->unavailableMedia, 0);
        QVERIFY(store.restore(copy->id(), checkpoint->id));
        QCOMPARE(readMedia(source), QByteArray("source"));
    }

    void usedOnlyBundleKeepsTimelineDespiteUnavailableUnusedAsset()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString source = dir.filePath(QStringLiteral("source.png"));
        QVERIFY(writeMedia(source, "used"));
        Project project = Project::createNew(QStringLiteral("Source"), {});
        QVERIFY(project.addAsset(imageAsset(QStringLiteral("used"), source)));
        QVERIFY(project.addAsset(imageAsset(QStringLiteral("unused"),
                                           dir.filePath(QStringLiteral("missing.png")))));
        QVERIFY(addImageClip(project, QStringLiteral("used"), 0));
        const auto before = timeline_review::build(project);
        QVERIFY(before);
        QCOMPARE(before->media, 2);
        QCOMPARE(before->usedMedia, 1);
        QVERIFY(!project_bundle::plan(project));
        const auto bundle = project_bundle::create(project, dir.filePath(QStringLiteral("bundle")),
                                                   project_bundle::Options{true});
        QVERIFY(bundle);
        const auto copy = project_format::loadFromFile(bundle->projectFile);
        QVERIFY(copy);
        const auto after = timeline_review::build(*copy);
        QVERIFY(after);
        QCOMPARE(after->media, 1);
        QCOMPARE(after->duration, before->duration);
        QCOMPARE(after->pictureFrames, before->pictureFrames);
        QCOMPARE(copy->timeline(), project.timeline());
        QCOMPARE(project.media().size(), size_t{2});
        const auto verified = project_bundle::verify(bundle->directory);
        QVERIFY(verified);
        QVERIFY(verified->problems.isEmpty());
        QCOMPARE(verified->files, 1);
    }
};

QTEST_GUILESS_MAIN(ProjectWorkflowIntegrationTest)
#include "tst_project_workflow_integration.moc"
