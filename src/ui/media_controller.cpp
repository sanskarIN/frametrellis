// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "ui/media_controller.h"

#include "core/ids.h"
#include "core/logging.h"
#include "media/folder_import.h"
#include "media/folder_relink.h"
#include "media/media_probe.h"
#include "project/media_audit.h"
#include "ui/project_controller.h"
#include "ui/title_image.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QLocale>
#include <QPointer>
#include <QSaveFile>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace ft::ui {

MediaController::MediaController(ProjectController* project,
                                 std::shared_ptr<ThumbnailRegistry> registry, QObject* parent)
    : QObject(parent)
    , m_project(project)
    , m_registry(std::move(registry))
{
    connect(&m_importer, &media::MediaImporter::finished, this, &MediaController::onImported);
    connect(&m_importer, &media::MediaImporter::pendingCountChanged, this,
            &MediaController::importingChanged);
    connect(m_project, &ProjectController::documentReplaced, this, [this] {
        // Invalidate both kinds of work before any observer is notified.
        // A synchronous observer may immediately start a scan for the new project.
        ++m_projectGeneration;
        ++m_folderScanGeneration;
        const bool hadScan = std::exchange(m_folderScanActive, false);
        const bool hadPending = m_importer.pendingCount() > 0;
        const QPointer<MediaController> owner(this);
        m_importer.cancelAll();
        if (owner && hadScan && !hadPending) {
            emit importingChanged();
        }
    });
    connect(m_project, &ProjectController::projectChanged, this, [this](const ChangeSet& changes) {
        if (changes.media || changes.trackStructure || !changes.tracks.isEmpty()) {
            refresh();
        }
    });
    refresh();
}

QStringList MediaController::nameFilters() const
{
    QStringList patterns;
    for (const QString& suffix : media::importFileSuffixes()) {
        patterns << QStringLiteral("*.") + suffix;
    }
    return {QStringLiteral("Media files (%1)").arg(patterns.join(QLatin1Char(' '))),
            QStringLiteral("All files (*)")};
}

void MediaController::refresh()
{
    m_registry->update(m_project->project().media());
    m_model.refresh(m_project->project());
}

void MediaController::importFiles(const QVariantList& urls)
{
    const auto projectGeneration = m_projectGeneration;
    const QPointer<MediaController> owner(this);
    QStringList paths;
    for (const QVariant& value : urls) {
        const QString text =
            value.typeId() == QMetaType::QUrl ? value.toUrl().toString() : value.toString();
        const QString path = ProjectController::localPath(text);
        if (!path.isEmpty() && !paths.contains(path)) {
            paths << path;
        }
    }
    QStringList fresh;
    int duplicates = 0;
    for (const QString& path : std::as_const(paths)) {
        if (m_project->project().assetByPath(path)) {
            ++duplicates;
        } else {
            fresh << path;
        }
    }
    if (duplicates > 0) {
        emit statusMessage(
            duplicates == 1
                ? QStringLiteral("That file is already in the media bin.")
                : QStringLiteral("%1 files are already in the media bin.").arg(duplicates));
    }
    if (!owner || projectGeneration != m_projectGeneration) {
        return;
    }
    if (!fresh.isEmpty()) {
        emit statusMessage(QStringLiteral("Importing %1 file(s)…").arg(fresh.size()));
        if (owner && projectGeneration == m_projectGeneration) {
            m_importer.import(fresh);
        }
    }
}

bool MediaController::importFolder(const QString& urlOrPath)
{
    if (importing()) {
        emit statusMessage(QStringLiteral("Finish the current media import before scanning "
                                          "another folder."));
        return false;
    }

    const QString directory = ProjectController::localPath(urlOrPath);
    const auto generation = ++m_folderScanGeneration;
    const QPointer<MediaController> owner(this);
    m_folderScanActive = true;
    emit importingChanged();
    if (!owner || generation != m_folderScanGeneration) {
        return false;
    }
    emit statusMessage(QStringLiteral("Scanning media folder in the background…"));
    if (!owner || generation != m_folderScanGeneration) {
        return false;
    }

    // The worker receives only a path, never the controller or live project.
    // The watcher delivers the result on the GUI thread and is owned by this controller.
    auto* watcher = new QFutureWatcher<Result<media::FolderImportScan>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation] {
        watcher->deleteLater();
        if (generation != m_folderScanGeneration) {
            return; // project replaced while discovery was running
        }

        const Result<media::FolderImportScan> scan = watcher->result();
        const QPointer<MediaController> live(this);
        m_folderScanActive = false;
        emit importingChanged();
        if (!live || generation != m_folderScanGeneration) {
            return;
        }
        if (!scan) {
            emit importProblems(QStringLiteral("Could not import the folder"),
                                scan.error().message);
            return;
        }
        if (scan->files.isEmpty()) {
            emit statusMessage(
                scan->truncated
                    ? QStringLiteral("Scan limit reached before any supported media was found.")
                    : QStringLiteral("No supported media files found in this folder."));
            return;
        }
        QVariantList paths;
        for (const QString& path : scan->files) {
            paths.append(path);
        }
        importFiles(paths); // Existing duplicate detection and background media probing.
        if (live && generation == m_folderScanGeneration && scan->truncated) {
            emit statusMessage(
                QStringLiteral("Folder scan limit reached: only %1 candidates were processed.")
                    .arg(scan->files.size()));
        }
    });
    watcher->setFuture(
        QtConcurrent::run([directory] { return media::discoverImportableFiles(directory); }));
    return true; // async acceptance, not the eventual scan/probe result
}

void MediaController::onImported(const std::vector<MediaAsset>& assets,
                                 const QList<media::MediaImporter::Failure>& failures)
{
    const auto generation = m_projectGeneration;
    const QPointer<MediaController> owner(this);
    std::vector<MediaAsset> fresh;
    for (const MediaAsset& asset : assets) {
        // Another import may have added the same file while this batch was probing.
        if (!m_project->project().assetByPath(asset.filePath)) {
            fresh.push_back(asset);
        }
    }
    if (!fresh.empty()) {
        const int count = static_cast<int>(fresh.size());
        if (m_project->execute(std::make_unique<AddMediaCommand>(std::move(fresh)))) {
            if (!owner || generation != m_projectGeneration) {
                return;
            }
            emit imported(count);
            if (!owner || generation != m_projectGeneration) {
                return;
            }
            emit statusMessage(QStringLiteral("Imported %1 file(s).").arg(count));
        }
    }
    if (!owner || generation != m_projectGeneration) {
        return;
    }
    if (!failures.isEmpty()) {
        QStringList lines;
        for (const auto& failure : failures) {
            lines << QStringLiteral("• %1").arg(failure.message);
        }
        emit importProblems(
            failures.size() == 1
                ? QStringLiteral("A file could not be imported")
                : QStringLiteral("%1 files could not be imported").arg(failures.size()),
            lines.join(QLatin1Char('\n')) +
                QStringLiteral("\n\nFrameTrellis supports common video, audio and image formats "
                               "that FFmpeg can decode. The files were not changed."));
    }
}

QString MediaController::createTitle(const QString& text, int fontPixels, const QString& color)
{
    if (!m_project->hasFilePath()) {
        emit importProblems(QStringLiteral("Save your project first"),
                            QStringLiteral("Save the project before creating a title, so its "
                                           "image can be kept beside the project file."));
        return {};
    }
    const Result<QImage> rendered = makeTitleImage(
        text, QSize(m_project->frameWidth(), m_project->frameHeight()), fontPixels, QColor(color));
    if (!rendered) {
        emit importProblems(QStringLiteral("Could not create title"), rendered.error().message);
        return {};
    }
    QDir projectDir(m_project->projectFolder());
    const QString folder = QStringLiteral("FrameTrellis Titles");
    if (!projectDir.mkpath(folder)) {
        emit importProblems(QStringLiteral("Could not create title"),
                            QStringLiteral("Could not create the title image folder."));
        return {};
    }
    const QString path = projectDir.filePath(folder + QStringLiteral("/title-") + createId() +
                                             QStringLiteral(".png"));
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) {
        emit importProblems(QStringLiteral("Could not create title"), output.errorString());
        return {};
    }
    if (!rendered->save(&output, "PNG") || !output.commit()) {
        output.cancelWriting();
        emit importProblems(QStringLiteral("Could not create title"),
                            QStringLiteral("The PNG image could not be saved."));
        return {};
    }
    Result<MediaAsset> asset = media::createAsset(path);
    if (!asset) {
        QFile::remove(path);
        emit importProblems(QStringLiteral("Could not import title"), asset.error().message);
        return {};
    }
    Id id = asset->id;
    std::vector<MediaAsset> items;
    items.push_back(std::move(asset).value());
    if (!m_project->execute(std::make_unique<AddMediaCommand>(std::move(items)))) {
        QFile::remove(path);
        return {};
    }
    emit imported(1);
    emit statusMessage(QStringLiteral("Created a title image alongside the project."));
    return id;
}

void MediaController::remove(const QString& assetId)
{
    const MediaAsset* asset = m_project->project().asset(assetId);
    if (!asset) {
        return;
    }
    const QString name = asset->name;
    if (m_project->execute(std::make_unique<RemoveMediaCommand>(assetId))) {
        emit statusMessage(
            QStringLiteral("Removed %1 from the project (the file on disk was not touched).")
                .arg(name));
    }
}

bool MediaController::removeUnused()
{
    int unused = 0;
    for (const MediaAsset& asset : m_project->project().media()) {
        if (!m_project->project().timeline().usesAsset(asset.id)) {
            ++unused;
        }
    }
    if (unused == 0) {
        emit statusMessage(QStringLiteral("All imported media is used on the timeline."));
        return false;
    }
    if (!m_project->execute(std::make_unique<RemoveUnusedMediaCommand>())) {
        return false;
    }
    emit statusMessage(
        QStringLiteral("Removed %1 unused media reference(s). Original files were not deleted.")
            .arg(unused));
    return true;
}

bool MediaController::relinkMissingFolder(const QString& urlOrPath)
{
    if (importing()) {
        emit statusMessage(QStringLiteral("Finish the current media scan before relinking."));
        return false;
    }
    std::vector<MediaAsset> missing;
    for (const MediaAsset& asset : m_project->project().media()) {
        if (asset.status == MediaStatus::Missing) {
            missing.push_back(asset);
        }
    }
    if (missing.empty()) {
        emit statusMessage(QStringLiteral("No offline media needs relinking."));
        return false;
    }

    const QString directory = ProjectController::localPath(urlOrPath);
    const auto generation = ++m_folderScanGeneration;
    const QPointer<MediaController> owner(this);
    m_folderScanActive = true;
    emit importingChanged();
    if (!owner || generation != m_folderScanGeneration) {
        return false;
    }
    emit statusMessage(QStringLiteral("Searching for missing media in the background…"));
    if (!owner || generation != m_folderScanGeneration) {
        return false;
    }

    auto* watcher = new QFutureWatcher<Result<media::FolderRelinkScan>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation, missing] {
        watcher->deleteLater();
        if (generation != m_folderScanGeneration) {
            return; // project was replaced; never mutate an unrelated document
        }
        const Result<media::FolderRelinkScan> scan = watcher->result();
        const QPointer<MediaController> live(this);
        m_folderScanActive = false;
        emit importingChanged();
        if (!live || generation != m_folderScanGeneration) {
            return;
        }
        if (!scan) {
            emit importProblems(QStringLiteral("Could not search for missing media"),
                                scan.error().message);
            return;
        }

        // A project can be edited while discovery runs: recheck every original
        // path/status, every candidate and the full timeline on the GUI thread.
        Project working = m_project->project();
        std::vector<MediaAsset> accepted;
        int incompatible = 0;
        int changed = scan->changedWhileProbing;
        for (const MediaAsset& updated : scan->candidates) {
            const MediaAsset* current = m_project->project().asset(updated.id);
            const auto snapshot =
                std::find_if(missing.begin(), missing.end(),
                             [&](const MediaAsset& asset) { return asset.id == updated.id; });
            if (!current || snapshot == missing.end() || current->status != MediaStatus::Missing ||
                current->filePath != snapshot->filePath) {
                ++incompatible;
                continue;
            }
            if (!media::folderRelinkProbeStillMatches(updated)) {
                ++changed;
                continue;
            }
            Project candidate = working;
            if (!candidate.replaceAsset(updated) || !candidate.validate()) {
                ++incompatible;
                continue; // source duration/channel/track constraints would be broken
            }
            working = std::move(candidate);
            accepted.push_back(updated);
        }
        // A long batch can spend additional time validating the timeline
        // after its first candidate was checked. Recheck the final set once
        // more before applying the single undoable edit.
        std::erase_if(accepted, [&](const MediaAsset& candidate) {
            if (media::folderRelinkProbeStillMatches(candidate)) {
                return false;
            }
            ++changed;
            return true;
        });
        if (!accepted.empty()) {
            const bool applied =
                m_project->execute(std::make_unique<RelinkMediaBatchCommand>(accepted));
            if (!live || generation != m_folderScanGeneration) {
                return;
            }
            if (!applied) {
                emit importProblems(
                    QStringLiteral("Could not relink missing media"),
                    QStringLiteral("The project changed before the batch was applied."));
                return;
            }
        }
        const int skipped = scan->unmatched + scan->ambiguous + scan->probeFailed +
                            scan->wrongKind + scan->skippedTruncated + incompatible + changed;
        QString notice =
            QStringLiteral("Relinked %1 missing media file(s), skipped %2 (%3 ambiguous).")
                .arg(accepted.size())
                .arg(skipped)
                .arg(scan->ambiguous);
        if (scan->truncated) {
            notice += QStringLiteral(" Scan limit reached; try a smaller folder.");
        }
        if (changed > 0) {
            notice += QStringLiteral(" %1 replacement file(s) changed; rescan to try again.")
                          .arg(changed);
        }
        emit statusMessage(notice);
    });
    watcher->setFuture(QtConcurrent::run(
        [directory, missing] { return media::discoverRelinkCandidates(directory, missing); }));
    return true;
}

bool MediaController::relink(const QString& assetId, const QString& urlOrPath)
{
    const MediaAsset* current = m_project->project().asset(assetId);
    if (!current) {
        return false;
    }
    const QString path = ProjectController::localPath(urlOrPath);
    Result<MediaInfo> info = media::probeMedia(path);
    if (!info) {
        emit importProblems(QStringLiteral("Could not relink the media"), info.error().message);
        return false;
    }
    if (info->kind != current->info.kind) {
        emit importProblems(QStringLiteral("Could not relink the media"),
                            QStringLiteral("The replacement must be the same kind of media (%1).")
                                .arg(mediaKindToString(current->info.kind)));
        return false;
    }
    MediaAsset updated = *current;
    updated.filePath = path;
    updated.info = std::move(info).value();
    updated.status = MediaStatus::Online;
    if (!m_project->execute(
            std::make_unique<UpdateMediaCommand>(updated, QStringLiteral("Relink Media")))) {
        emit importProblems(
            QStringLiteral("Could not relink the media"),
            QStringLiteral("The replacement file is shorter than the clips that use it, or lacks "
                           "the audio or video they need."));
        return false;
    }
    emit statusMessage(QStringLiteral("Relinked %1.").arg(QFileInfo(path).fileName()));
    return true;
}

QVariantMap MediaController::mediaProperties(const QString& assetId) const
{
    const Project& project = m_project->project();
    const MediaAsset* asset = project.asset(assetId);
    if (!asset) {
        return {};
    }
    const MediaInfo& info = asset->info;
    QString status = QStringLiteral("Unknown");
    switch (asset->status) {
    case MediaStatus::Online:
        status = QStringLiteral("Online");
        break;
    case MediaStatus::Missing:
        status = QStringLiteral("Offline (missing)");
        break;
    case MediaStatus::Changed:
        status = QStringLiteral("Changed since import");
        break;
    default:
        break;
    }

    const QString na = QStringLiteral("N/A");
    const QString resolution = info.hasVideo && info.width > 0 && info.height > 0
                                   ? QStringLiteral("%1 × %2").arg(info.width).arg(info.height)
                                   : na;
    const QString frameRate =
        info.hasVideo && info.frameRate.isValid()
            ? QStringLiteral("%1 fps").arg(QString::number(info.frameRate.toDouble(), 'f', 3))
            : na;
    const QString duration = info.kind == MediaKind::Image ? QStringLiteral("Still image")
                                                           : formatDuration(info.durationUs);
    const QString fileSize =
        info.fileSize > 0 ? QLocale().formattedDataSize(info.fileSize) : QStringLiteral("Unknown");
    const QString modified = info.lastModified.isValid()
                                 ? info.lastModified.toUTC().toString(Qt::ISODate)
                                 : QStringLiteral("Unknown");
    return {
        {QStringLiteral("assetId"), asset->id},
        {QStringLiteral("name"), asset->name},
        {QStringLiteral("filePath"), asset->filePath},
        {QStringLiteral("kind"), mediaKindToString(info.kind)},
        {QStringLiteral("hasVideo"), info.hasVideo},
        {QStringLiteral("hasAudio"), info.hasAudio},
        {QStringLiteral("status"), status},
        {QStringLiteral("duration"), duration},
        {QStringLiteral("resolution"), resolution},
        {QStringLiteral("frameRate"), frameRate},
        {QStringLiteral("videoCodec"), info.videoCodec.isEmpty() ? na : info.videoCodec},
        {QStringLiteral("audioCodec"), info.audioCodec.isEmpty() ? na : info.audioCodec},
        {QStringLiteral("container"), info.container.isEmpty() ? na : info.container},
        {QStringLiteral("sampleRate"), info.hasAudio && info.audioSampleRate > 0
                                           ? QStringLiteral("%1 Hz").arg(info.audioSampleRate)
                                           : na},
        {QStringLiteral("channels"),
         info.hasAudio && info.audioChannels > 0 ? QString::number(info.audioChannels) : na},
        {QStringLiteral("fileSize"), fileSize},
        {QStringLiteral("lastModified"), modified},
        {QStringLiteral("timelineUses"), QString::number(static_cast<qulonglong>(
                                             project.timeline().clipsUsingAsset(assetId).size()))},
    };
}

bool MediaController::copyMediaProperties(const QString& assetId)
{
    const QVariantMap facts = mediaProperties(assetId);
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (facts.isEmpty() || !clipboard) {
        return false;
    }
    const QList<QPair<QString, QString>> fields = {
        {QStringLiteral("Name"), QStringLiteral("name")},
        {QStringLiteral("File"), QStringLiteral("filePath")},
        {QStringLiteral("Type"), QStringLiteral("kind")},
        {QStringLiteral("Status"), QStringLiteral("status")},
        {QStringLiteral("Duration"), QStringLiteral("duration")},
        {QStringLiteral("Resolution"), QStringLiteral("resolution")},
        {QStringLiteral("Source frame rate"), QStringLiteral("frameRate")},
        {QStringLiteral("Video codec"), QStringLiteral("videoCodec")},
        {QStringLiteral("Audio codec"), QStringLiteral("audioCodec")},
        {QStringLiteral("Container"), QStringLiteral("container")},
        {QStringLiteral("Audio sample rate"), QStringLiteral("sampleRate")},
        {QStringLiteral("Audio channels"), QStringLiteral("channels")},
        {QStringLiteral("File size"), QStringLiteral("fileSize")},
        {QStringLiteral("Last modified (UTC)"), QStringLiteral("lastModified")},
        {QStringLiteral("Timeline uses"), QStringLiteral("timelineUses")},
        {QStringLiteral("Media ID"), QStringLiteral("assetId")},
    };
    QStringList lines;
    for (const auto& [label, key] : fields) {
        // Keep each fact on a single line, even for unusual source filenames.
        QString value = facts.value(key).toString();
        value.replace(QLatin1Char('\r'), QStringLiteral("\\r"));
        value.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
        lines << QStringLiteral("%1: %2").arg(label, value);
    }
    clipboard->setText(lines.join(QLatin1Char('\n')));
    emit statusMessage(QStringLiteral("Copied read-only media properties."));
    return true;
}

QString MediaController::sourcePreviewUrl(const QString& assetId, int sourceFrame) const
{
    const Project& project = m_project->project();
    const MediaAsset* asset = project.asset(assetId);
    if (!asset || asset->info.kind != MediaKind::Video || !asset->info.hasVideo ||
        asset->status == MediaStatus::Missing || sourceFrame < 0) {
        return {};
    }
    const FrameRate& rate = project.settings().frameRate;
    const auto total = asset->lengthInFrames(rate);
    if (!total || sourceFrame >= *total) {
        return {};
    }
    // Only a validated project asset ID is embedded here: file paths are never
    // exposed to image-provider URLs, and the rate is kept rational (e.g. 30000/1001).
    return QStringLiteral("image://ft-thumbnail/%1?frame=%2&fpsNum=%3&fpsDen=%4")
        .arg(assetId)
        .arg(sourceFrame)
        .arg(rate.numerator())
        .arg(rate.denominator());
}

void MediaController::revealInFolder(const QString& assetId) const
{
    if (const MediaAsset* asset = m_project->project().asset(assetId)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(asset->filePath).absolutePath()));
    }
}

bool MediaController::exportMediaAudit(const QString& urlOrPath)
{
    const QString path = ProjectController::localPath(urlOrPath);
    const Status saved = media_audit::saveReport(m_project->project(), path, m_project->filePath());
    if (!saved) {
        emit importProblems(QStringLiteral("Could not export the media audit"),
                            saved.error().message);
        return false;
    }
    emit statusMessage(QStringLiteral("Saved read-only media audit JSON report."));
    return true;
}

bool MediaController::exportMediaAuditCsv(const QString& urlOrPath)
{
    const QString path = ProjectController::localPath(urlOrPath);
    const Status saved =
        media_audit::saveCsvReport(m_project->project(), path, m_project->filePath());
    if (!saved) {
        emit importProblems(QStringLiteral("Could not export the CSV media audit"),
                            saved.error().message);
        return false;
    }
    emit statusMessage(QStringLiteral("Saved read-only media audit CSV report."));
    return true;
}

void MediaController::rescan()
{
    const QList<Id> missing = m_project->document()->refreshMediaStatus();
    emit statusMessage(missing.isEmpty()
                           ? QStringLiteral("All media files are available.")
                           : QStringLiteral("%1 media file(s) are offline.").arg(missing.size()));
}

} // namespace ft::ui
