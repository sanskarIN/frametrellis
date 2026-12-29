// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "ui/project_controller.h"

#include "core/logging.h"
#include "core/timecode.h"
#include "project/project_checkpoints.h"
#include "project/project_diff.h"
#include "project/project_serializer.h"
#include "project/timeline_review.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#include <utility>

namespace ft::ui {

namespace {
constexpr int kMaxRecent = 10;
constexpr int kAutosaveIntervalMs = 60'000;
const QString kRecentKey = QStringLiteral("project/recent");

QString autosaveKey(const QString& path)
{
    const QString cleanPath = QDir::cleanPath(path);
#ifdef Q_OS_WIN
    return cleanPath.toCaseFolded();
#else
    return cleanPath;
#endif
}

bool matchesAutosaveMetadata(const QString& path, const QByteArray& expected)
{
    const QFileInfo info(path);
    QFile file(path);
    return info.isFile() && !info.isSymLink() && info.size() == expected.size() &&
           file.open(QIODevice::ReadOnly) && file.read(expected.size() + 1) == expected &&
           file.error() == QFileDevice::NoError;
}

QByteArray autosaveDigest(const QString& path)
{
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || info.isSymLink() || info.size() > project_format::kMaxDocumentBytes ||
        !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 total = 0;
    char data[64 * 1024];
    while (true) {
        const qint64 count = file.read(data, sizeof(data));
        if (count < 0 || total + count > project_format::kMaxDocumentBytes) {
            return {};
        }
        if (count == 0) {
            return hash.result();
        }
        total += count;
        hash.addData(QByteArrayView(data, count));
    }
}

// Quote CSV cells per RFC 4180 and neutralize leading spreadsheet formula syntax
// for untrusted names, paths and identifiers. Quotes alone do not prevent execution.
QByteArray csvCell(QString value)
{
    const QString leading = value.trimmed();
    if (!leading.isEmpty() &&
        (leading.startsWith(QLatin1Char('=')) || leading.startsWith(QLatin1Char('+')) ||
         leading.startsWith(QLatin1Char('-')) || leading.startsWith(QLatin1Char('@')))) {
        value.prepend(QLatin1Char('\''));
    }
    if (!value.isEmpty() &&
        (value.startsWith(QLatin1Char('\t')) || value.startsWith(QLatin1Char('\r')) ||
         value.startsWith(QLatin1Char('\n')))) {
        value.prepend(QLatin1Char('\''));
    }
    value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return (QLatin1Char('"') + value + QLatin1Char('"')).toUtf8();
}
} // namespace

ProjectController::ProjectController(QObject* parent)
    : QObject(parent)
{
    loadRecent();
    adopt(std::make_unique<ProjectDocument>(
        Project::createNew(QStringLiteral("Untitled"), ProjectSettings{})));
    m_autosaveTimer.setInterval(kAutosaveIntervalMs);
    connect(&m_autosaveTimer, &QTimer::timeout, this, &ProjectController::autosave);
    m_autosaveTimer.start();
    scanAutosaves();
}

ProjectController::~ProjectController() = default;

QString ProjectController::localPath(const QString& pathOrUrl)
{
    const QUrl url(pathOrUrl);
    if (url.isLocalFile()) {
        return QDir::cleanPath(url.toLocalFile());
    }
    return pathOrUrl.isEmpty() ? QString()
                               : QDir::cleanPath(QFileInfo(pathOrUrl).absoluteFilePath());
}

QString ProjectController::autosaveDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
           QStringLiteral("/autosave");
}

QString ProjectController::canonicalAutosavePath() const
{
    return QDir(autosaveDirectory()).filePath(project().id() + QStringLiteral(".ftproj"));
}

QString ProjectController::autosavePath() const
{
    if (!m_activeRecoveryAutosave.isEmpty()) {
        return m_activeRecoveryAutosave;
    }
    QString canonical = canonicalAutosavePath();
    if (!m_skippedAutosaves.contains(autosaveKey(canonical))) {
        return canonical;
    }
    // Recovering a renamed copy of this project must not replace the failed
    // canonical backup. Timer writes and save cleanup use this same private path.
    return QDir(autosaveDirectory())
        .filePath(project().id() + QStringLiteral("-recovered-") + m_recoverySessionId +
                  QStringLiteral(".ftproj"));
}

void ProjectController::adopt(std::unique_ptr<ProjectDocument> document,
                              bool preserveMatchingAutosave, const QString& activeRecoveryAutosave)
{
    if (m_document &&
        (!preserveMatchingAutosave || m_document->project().id() != document->project().id())) {
        retireSessionAutosave();
    }
    m_autosaveReceipt = {};
    m_document = std::move(document);
    m_reportedAutosaveCollision = false;
    m_activeRecoveryAutosave = activeRecoveryAutosave;
    connect(m_document.get(), &ProjectDocument::changed, this, [this](const ChangeSet& changes) {
        if (changes.settings) {
            emit settingsChanged();
            emit documentStateChanged();
        }
        emit projectChanged(changes);
    });
    connect(m_document.get(), &ProjectDocument::historyChanged, this,
            &ProjectController::historyChanged);
    connect(m_document.get(), &ProjectDocument::modifiedChanged, this,
            &ProjectController::documentStateChanged);
    connect(m_document.get(), &ProjectDocument::filePathChanged, this,
            &ProjectController::documentStateChanged);
    emit documentReplaced();
    emit documentStateChanged();
    emit historyChanged();
    emit settingsChanged();
    emit projectChanged(ChangeSet::everything());
}

bool ProjectController::execute(std::unique_ptr<EditCommand> command)
{
    const QString text = command ? command->text() : QString();
    const Status status = m_document->execute(std::move(command));
    if (!status) {
        emit statusMessage(status.error().message);
        qCInfo(lcUi) << "Edit refused:" << text << status.error().toString();
        return false;
    }
    return true;
}

QString ProjectController::title() const
{
    return m_document->displayName() +
           (m_document->isModified() ? QStringLiteral(" •") : QString());
}

QString ProjectController::settingsSummary() const
{
    return project().settings().summary();
}

QVariantList ProjectController::presets() const
{
    QVariantList list;
    for (const ProjectPreset& preset : projectPresets()) {
        list.append(QVariantMap{{QStringLiteral("name"), preset.name},
                                {QStringLiteral("summary"), preset.settings.summary()}});
    }
    return list;
}

bool ProjectController::newProject(int presetIndex, const QString& name)
{
    const QList<ProjectPreset> presets = projectPresets();
    const ProjectSettings settings = presetIndex >= 0 && presetIndex < presets.size()
                                         ? presets.at(presetIndex).settings
                                         : ProjectSettings{};
    adopt(std::make_unique<ProjectDocument>(Project::createNew(name, settings)));
    emit statusMessage(QStringLiteral("Created a new project (%1).").arg(settings.summary()));
    return true;
}

bool ProjectController::openProject(const QString& pathOrUrl)
{
    const QString path = localPath(pathOrUrl);
    Result<std::unique_ptr<ProjectDocument>> loaded = ProjectDocument::load(path);
    if (!loaded) {
        reportError(QStringLiteral("Could not open the project"), loaded.error());
        if (loaded.error().code == ErrorCode::NotFound) {
            m_recent.removeAll(path);
            QSettings().setValue(kRecentKey, m_recent);
            emit recentProjectsChanged();
        }
        return false;
    }
    adopt(std::move(loaded).value());
    addRecent(path);
    int missing = 0;
    for (const MediaAsset& asset : project().media()) {
        missing += asset.status == MediaStatus::Missing ? 1 : 0;
    }
    if (missing > 0) {
        emit errorOccurred(
            QStringLiteral("Some media files are missing"),
            QStringLiteral(
                "%1 media file(s) used by this project could not be found. They are marked "
                "as offline in the media bin; use \"Relink\" to locate them. Offline clips "
                "show a red placeholder and the project cannot be exported until they are "
                "relinked.")
                .arg(missing));
    } else {
        emit statusMessage(QStringLiteral("Opened %1.").arg(QFileInfo(path).fileName()));
    }
    return true;
}

bool ProjectController::renameProject(const QString& newName)
{
    const QString name = newName.trimmed();
    if (name.isEmpty() || name.size() > 120) {
        emit statusMessage(QStringLiteral("Choose a project name between 1 and 120 characters."));
        return false;
    }
    if (name == project().name()) {
        return true; // No change or Undo entry for renaming to the current name.
    }
    if (!execute(std::make_unique<ProjectSettingsCommand>(project().settings(), name,
                                                          QStringLiteral("Rename Project")))) {
        return false;
    }
    emit statusMessage(QStringLiteral("Renamed project to %1.").arg(name));
    return true;
}

QString ProjectController::checkpointDirectory()
{
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("checkpoints"));
}

QVariantMap ProjectController::checkpointHistory() const
{
    const auto history = checkpoints::Store(checkpointDirectory()).list(project().id());
    if (!history) {
        return {{QStringLiteral("error"), history.error().toString()}};
    }
    QVariantList entries;
    for (const checkpoints::Entry& entry : history->entries) {
        entries.append(QVariantMap{
            {QStringLiteral("id"), entry.id},
            {QStringLiteral("label"), entry.label},
            {QStringLiteral("projectName"), entry.projectName},
            {QStringLiteral("originalPath"), entry.originalPath},
            {QStringLiteral("createdAt"), entry.createdAt.toUTC().toString(Qt::ISODateWithMs)},
            {QStringLiteral("displayDate"),
             QLocale().toString(entry.createdAt.toLocalTime(), QLocale::ShortFormat)},
            {QStringLiteral("bytes"), entry.bytes},
            {QStringLiteral("readable"), entry.readable},
            {QStringLiteral("error"), entry.error},
        });
    }
    return {{QStringLiteral("projectId"), project().id()},
            {QStringLiteral("entries"), entries},
            {QStringLiteral("limit"), checkpoints::kMaxCheckpointsPerProject},
            {QStringLiteral("truncated"), history->truncated}};
}

bool ProjectController::createCheckpoint(const QString& label)
{
    const auto saved =
        checkpoints::Store(checkpointDirectory()).create(project(), label, m_document->filePath());
    if (!saved) {
        reportError(QStringLiteral("Could not create checkpoint"), saved.error());
        return false;
    }
    emit statusMessage(QStringLiteral("Created checkpoint: %1.").arg(saved->label));
    return true;
}

QVariantMap ProjectController::compareCheckpoint(const QString& projectId,
                                                 const QString& checkpointId) const
{
    if (projectId != project().id()) {
        return {{QStringLiteral("error"), QStringLiteral("The current project has changed.")}};
    }
    const auto previous =
        checkpoints::Store(checkpointDirectory()).restore(projectId, checkpointId);
    if (!previous) {
        return {{QStringLiteral("error"), previous.error().toString()}};
    }
    const auto report = project_diff::compare(*previous, project());
    if (!report) {
        return {{QStringLiteral("error"), report.error().toString()}};
    }
    return project_diff::toJson(*report).toVariantMap();
}

bool ProjectController::restoreCheckpoint(const QString& projectId, const QString& checkpointId)
{
    // The confirmation dialog may have been open while the project was
    // replaced. Never apply a stale checkpoint selection to a different ID.
    if (projectId != project().id()) {
        emit errorOccurred(QStringLiteral("Could not open checkpoint"),
                           QStringLiteral("The current project has changed."));
        return false;
    }
    auto restored = checkpoints::Store(checkpointDirectory()).restore(projectId, checkpointId);
    if (!restored) {
        reportError(QStringLiteral("Could not open checkpoint"), restored.error());
        return false;
    }
    auto document = std::make_unique<ProjectDocument>(std::move(restored).value());
    document->refreshMediaStatus();
    document->markModified();
    const QString originalPath = m_document->filePath();
    // This is a same-ID replacement, not a newly opened project. A recovered
    // alternate must remain active here, even after a restart that no longer
    // records the failed canonical path in m_skippedAutosaves.
    const QString activeRecoveryAutosave = m_activeRecoveryAutosave;
    adopt(std::move(document), true, activeRecoveryAutosave);
    if (!writeAutosave(originalPath)) {
        emit statusMessage(QStringLiteral("Opened checkpoint, but recovery could not be refreshed. "
                                          "Save As to keep this work."));
    } else {
        emit statusMessage(
            QStringLiteral("Opened checkpoint as unsaved work. Save As to keep it."));
    }
    return true;
}

bool ProjectController::removeCheckpoint(const QString& projectId, const QString& checkpointId)
{
    if (projectId != project().id()) {
        emit errorOccurred(QStringLiteral("Could not remove checkpoint"),
                           QStringLiteral("The current project has changed."));
        return false;
    }
    const Status removed =
        checkpoints::Store(checkpointDirectory()).remove(projectId, checkpointId);
    if (!removed) {
        reportError(QStringLiteral("Could not remove checkpoint"), removed.error());
        return false;
    }
    emit statusMessage(QStringLiteral("Removed checkpoint."));
    return true;
}

bool ProjectController::save()
{
    if (!m_document->hasFilePath()) {
        return false;
    }
    return saveAs(m_document->filePath());
}

bool ProjectController::saveAs(const QString& pathOrUrl)
{
    QString path = localPath(pathOrUrl);
    if (path.isEmpty()) {
        return false;
    }
    if (QFileInfo(path).suffix().compare(QLatin1String(project_format::kFileSuffix),
                                         Qt::CaseInsensitive) != 0) {
        path += QLatin1Char('.') + QLatin1String(project_format::kFileSuffix);
    }
    if (const Status saved = m_document->saveAs(path); !saved) {
        reportError(QStringLiteral("Could not save the project"), saved.error());
        return false;
    }
    retireSessionAutosave();
    addRecent(path);
    emit statusMessage(QStringLiteral("Saved %1.").arg(QFileInfo(path).fileName()));
    return true;
}

bool ProjectController::exportClipListCsv(const QString& pathOrUrl)
{
    const QString path = localPath(pathOrUrl);
    if (path.trimmed().isEmpty() ||
        QFileInfo(path).suffix().compare(QLatin1String("csv"), Qt::CaseInsensitive) != 0) {
        emit errorOccurred(QStringLiteral("Could not export the clip list"),
                           QStringLiteral("Choose a filename ending in .csv."));
        return false;
    }

    const QString destination = canonicalMediaKey(path);
    if ((m_document->hasFilePath() && destination == canonicalMediaKey(m_document->filePath())) ||
        project().assetByPath(path)) {
        emit errorOccurred(QStringLiteral("Could not export the clip list"),
                           QStringLiteral("The report cannot overwrite project or source media."));
        return false;
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        emit errorOccurred(QStringLiteral("Could not export the clip list"), file.errorString());
        return false;
    }

    // UTF-8 BOM helps spreadsheet programs recognize names from non-Latin scripts.
    const QByteArray header =
        "track,track_type,clip_id,source_name,source_path,"
        "start_frame,end_frame_exclusive,duration_frames,source_in_frame,"
        "source_out_frame_exclusive,start_timecode,end_timecode_exclusive\r\n";
    if (file.write("\xEF\xBB\xBF", 3) != 3 || file.write(header) != header.size()) {
        file.cancelWriting();
        emit errorOccurred(QStringLiteral("Could not export the clip list"),
                           QStringLiteral("Could not write the report header."));
        return false;
    }

    const auto rate = project().settings().frameRate;
    for (const Track& track : project().timeline().tracks()) {
        for (const Clip& clip : track.clips) {
            const MediaAsset* source = project().asset(clip.assetId);
            const QStringList columns{track.name,
                                      track.kind == TrackKind::Video ? QStringLiteral("video")
                                                                     : QStringLiteral("audio"),
                                      clip.id,
                                      source ? source->name : QString(),
                                      source ? source->filePath : QString(),
                                      QString::number(clip.start),
                                      QString::number(clip.end()),
                                      QString::number(clip.duration),
                                      QString::number(clip.sourceIn),
                                      QString::number(clip.sourceOut()),
                                      timecode::format(clip.start, rate),
                                      timecode::format(clip.end(), rate)};
            QByteArray row;
            for (qsizetype i = 0; i < columns.size(); ++i) {
                if (i != 0) {
                    row.append(',');
                }
                row.append(csvCell(columns.at(i)));
            }
            row.append("\r\n");
            if (file.write(row) != row.size()) {
                file.cancelWriting();
                emit errorOccurred(QStringLiteral("Could not export the clip list"),
                                   QStringLiteral("Could not write the clip list."));
                return false;
            }
        }
    }
    if (!file.commit()) {
        emit errorOccurred(QStringLiteral("Could not export the clip list"), file.errorString());
        return false;
    }
    emit statusMessage(QStringLiteral("Saved timeline clip list as CSV."));
    return true;
}

QVariantMap ProjectController::timelineReview() const
{
    const auto report = timeline_review::build(project());
    if (!report) {
        return {{QStringLiteral("error"), report.error().toString()}};
    }
    return timeline_review::toJson(*report, 200).toVariantMap();
}

bool ProjectController::exportTimelineReview(const QString& pathOrUrl)
{
    const QString path = localPath(pathOrUrl);
    const Status saved = timeline_review::save(project(), path, m_document->filePath());
    if (!saved) {
        reportError(QStringLiteral("Could not export the timeline review"), saved.error());
        return false;
    }
    emit statusMessage(QStringLiteral("Saved timeline review."));
    return true;
}

void ProjectController::undo()
{
    if (const Status done = m_document->undo(); !done) {
        emit statusMessage(done.error().message);
    } else if (!m_document->isModified()) {
        retireSessionAutosave();
    }
}

void ProjectController::redo()
{
    if (const Status done = m_document->redo(); !done) {
        emit statusMessage(done.error().message);
    } else if (!m_document->isModified()) {
        retireSessionAutosave();
    }
}

QString ProjectController::suggestedFileName() const
{
    QString base = project().name().trimmed();
    static const QString forbidden = QStringLiteral("\\/:*?\"<>|");
    for (const QChar c : forbidden) {
        base.replace(c, QLatin1Char('_'));
    }
    if (base.isEmpty()) {
        base = QStringLiteral("Untitled");
    }
    return base + QLatin1Char('.') + QLatin1String(project_format::kFileSuffix);
}

QString ProjectController::projectFolder() const
{
    if (m_document->hasFilePath()) {
        return QFileInfo(m_document->filePath()).absolutePath();
    }
    return QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
}

void ProjectController::addRecent(const QString& path)
{
    m_recent.removeAll(path);
    m_recent.prepend(path);
    while (m_recent.size() > kMaxRecent) {
        m_recent.removeLast();
    }
    QSettings().setValue(kRecentKey, m_recent);
    emit recentProjectsChanged();
}

void ProjectController::loadRecent()
{
    m_recent = QSettings().value(kRecentKey).toStringList();
    m_recent.erase(
        std::remove_if(m_recent.begin(), m_recent.end(),
                       [](const QString& p) { return p.isEmpty() || !QFileInfo::exists(p); }),
        m_recent.end());
}

void ProjectController::clearRecentProjects()
{
    m_recent.clear();
    QSettings().remove(kRecentKey);
    emit recentProjectsChanged();
}

void ProjectController::autosave()
{
    if (!m_document || !m_document->isModified()) {
        return;
    }
    const QString path = autosavePath();
    const QFileInfo body(path);
    const QFileInfo sidecar(path + QStringLiteral(".json"));
    const bool occupied =
        body.exists() || body.isSymLink() || sidecar.exists() || sidecar.isSymLink();
    if (occupied && !ownsAutosave(path, m_autosaveReceipt)) {
        if (!std::exchange(m_reportedAutosaveCollision, true)) {
            emit statusMessage(QStringLiteral("Autosave paused to preserve an existing backup. "
                                              "Save your project to keep these edits."));
        }
        return;
    }
    m_reportedAutosaveCollision = false;
    // Explicitly selected recovery and checkpoint restores have their own
    // refresh path. This check protects ordinary unattended timer writes.
    (void)writeAutosave();
}

bool ProjectController::writeAutosave(const QString& originalPath)
{
    if (!m_document || !m_document->isModified()) {
        return false;
    }
    if (!QDir().mkpath(autosaveDirectory())) {
        qCWarning(lcUi) << "Could not create autosave directory";
        return false;
    }
    const QString path = autosavePath();
    QByteArray digest;
    if (const Status saved = m_document->saveCopy(path, &digest); !saved) {
        qCWarning(lcUi) << "Autosave failed:" << saved.error().toString();
        return false;
    }
    // Publishing only the document is not a complete receipt. Never retire it
    // on an undo/redo unless this autosave also publishes its own metadata.
    m_autosaveReceipt = {};
    QString sourcePath = m_document->filePath();
    if (sourcePath.isEmpty()) {
        sourcePath = originalPath;
    }
    if (sourcePath.isEmpty()) {
        // A later timer save of a recovered document must not erase its
        // original location from the already-written recovery metadata.
        const QFileInfo existing(autosavePath() + QStringLiteral(".json"));
        QFile previous(existing.absoluteFilePath());
        constexpr qint64 kMaxMetadataBytes = 64LL * 1024;
        if (existing.isFile() && !existing.isSymLink() && existing.size() <= kMaxMetadataBytes &&
            previous.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = previous.read(kMaxMetadataBytes + 1);
            if (bytes.size() <= kMaxMetadataBytes) {
                sourcePath = QJsonDocument::fromJson(bytes)
                                 .object()
                                 .value(QStringLiteral("originalPath"))
                                 .toString();
            }
        }
    }
    QJsonObject meta{
        {QStringLiteral("originalPath"), sourcePath},
        {QStringLiteral("name"), project().name()},
        {QStringLiteral("savedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("writeId"), createId()}};
    const QString metadataPath = path + QStringLiteral(".json");
    const QFileInfo metadataInfo(metadataPath);
    if (metadataInfo.isSymLink() || (metadataInfo.exists() && !metadataInfo.isFile())) {
        qCWarning(lcUi) << "Invalid autosave metadata destination";
        return false;
    }
    const QByteArray bytes = QJsonDocument(meta).toJson();
    QSaveFile file(metadataPath);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        qCWarning(lcUi) << "Autosave metadata could not be committed:" << file.errorString();
        return false;
    }
    m_autosaveReceipt = {path, std::move(digest), bytes};
    qCDebug(lcUi) << "Autosaved to" << path;
    return true;
}

bool ProjectController::ownsAutosave(const QString& path, const AutosaveReceipt& receipt)
{
    return !receipt.path.isEmpty() && receipt.path == path && !receipt.projectDigest.isEmpty() &&
           matchesAutosaveMetadata(path + QStringLiteral(".json"), receipt.metadata) &&
           autosaveDigest(path) == receipt.projectDigest;
}

void ProjectController::retireSessionAutosave()
{
    // Opening a saved project with this ID does not establish ownership of a
    // crash backup. Save and document replacement may only retire our receipt.
    const AutosaveReceipt receipt = std::exchange(m_autosaveReceipt, AutosaveReceipt{});
    if (!ownsAutosave(autosavePath(), receipt)) {
        return;
    }
    const QString metadataPath = receipt.path + QStringLiteral(".json");
    if (!QFile::remove(receipt.path)) {
        qCWarning(lcUi) << "Could not retire the stale autosave" << receipt.path;
        return;
    }
    if (matchesAutosaveMetadata(metadataPath, receipt.metadata)) {
        QFile::remove(metadataPath);
    }
}

void ProjectController::removeOwnAutosave()
{
    retireSessionAutosave();
}

void ProjectController::scanAutosaves()
{
    m_recovery.clear();
    QDirIterator it(autosaveDirectory(), {QStringLiteral("*.ftproj")}, QDir::Files);
    QFileInfo newest;
    const QString activeKey = autosaveKey(autosavePath());
    while (it.hasNext()) {
        const QFileInfo candidate(it.next());
        const QString key = autosaveKey(candidate.filePath());
        if (key == activeKey || m_skippedAutosaves.contains(key) || candidate.isSymLink() ||
            !candidate.isFile() || candidate.size() <= 0 ||
            candidate.size() > project_format::kMaxDocumentBytes) {
            continue;
        }
        if (newest.filePath().isEmpty() || candidate.lastModified() > newest.lastModified() ||
            (candidate.lastModified() == newest.lastModified() &&
             candidate.filePath() < newest.filePath())) {
            newest = candidate;
        }
    }
    if (!newest.filePath().isEmpty()) {
        const QString path = newest.filePath();
        const QFileInfo metaInfo(path + QStringLiteral(".json"));
        QFile metaFile(metaInfo.absoluteFilePath());
        QJsonObject meta;
        constexpr qint64 kMaxMetadataBytes = 64LL * 1024;
        if (metaInfo.isFile() && !metaInfo.isSymLink() && metaInfo.size() <= kMaxMetadataBytes &&
            metaFile.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = metaFile.read(kMaxMetadataBytes + 1);
            if (bytes.size() <= kMaxMetadataBytes) {
                meta = QJsonDocument::fromJson(bytes).object();
            }
        }
        m_recovery = QVariantMap{
            {QStringLiteral("autosavePath"), path},
            {QStringLiteral("originalPath"), meta.value(QStringLiteral("originalPath")).toString()},
            {QStringLiteral("name"), meta.value(QStringLiteral("name")).toString()},
            {QStringLiteral("savedAt"),
             QLocale().toString(newest.lastModified(), QLocale::ShortFormat)}};
    }
    emit recoveryChanged();
}

bool ProjectController::recoverAutosave()
{
    const QString autosaveFile = m_recovery.value(QStringLiteral("autosavePath")).toString();
    if (autosaveFile.isEmpty()) {
        return false;
    }
    Result<Project> project = project_format::loadFromFile(autosaveFile);
    if (!project) {
        m_skippedAutosaves.insert(autosaveKey(autosaveFile));
        scanAutosaves();
        const Error& reason = project.error();
        reportError(
            QStringLiteral("The recovered project could not be opened"),
            makeError(reason.code,
                      reason.message + QStringLiteral("\n\nThe backup was left untouched: %1")
                                           .arg(QDir::toNativeSeparators(autosaveFile)),
                      reason.detail));
        return false;
    }
    // The recovered document starts unsaved: "Save" asks for a file name and "Save As" may
    // overwrite the original once the user has checked the recovered edit.
    auto document = std::make_unique<ProjectDocument>(std::move(project).value());
    document->refreshMediaStatus();
    document->markModified();
    const QString originalPath = m_recovery.value(QStringLiteral("originalPath")).toString();
    // A second crash can leave the alternate snapshot newer than the failed
    // canonical one. Reuse the selected alternate across launches rather than
    // promoting it over canonical evidence that this launch has not examined.
    const QString name = QFileInfo(autosaveFile).completeBaseName();
    const QString alternatePrefix = document->project().id() + QStringLiteral("-recovered-");
    const QString suffix = name.mid(alternatePrefix.size());
    const QUuid session = QUuid::fromString(suffix);
    const bool isGeneratedAlternate = name.startsWith(alternatePrefix) && !session.isNull() &&
                                      session.toString(QUuid::WithoutBraces) == suffix;
    QString activeRecoveryAutosave = isGeneratedAlternate ? autosaveFile : QString{};
    if (activeRecoveryAutosave.isEmpty()) {
        const QDir directory(autosaveDirectory());
        const Id projectId = document->project().id();
        const QString canonical = directory.filePath(projectId + QStringLiteral(".ftproj"));
        const QFileInfo canonicalInfo(canonical);
        const QFileInfo canonicalMetadata(canonical + QStringLiteral(".json"));
        // The selected backup authorizes refreshing itself, not replacing a different
        // snapshot with the same project ID. Publish new recovery edits separately.
        if (autosaveKey(canonical) != autosaveKey(autosaveFile) &&
            (canonicalInfo.isFile() || canonicalInfo.isSymLink() || canonicalMetadata.isFile() ||
             canonicalMetadata.isSymLink())) {
            activeRecoveryAutosave = directory.filePath(
                projectId + QStringLiteral("-recovered-") + createId() + QStringLiteral(".ftproj"));
        }
    }
    adopt(std::move(document), true, activeRecoveryAutosave);
    // A recovered document normally retains the same project ID and therefore the
    // *same* autosave path. Do not delete that file before the user saves: a second
    // crash immediately after recovery would otherwise lose the only backup.
    // saveCopy() uses QSaveFile, so an unsuccessful refresh leaves the old copy intact.
    const QString refreshedPath = autosavePath();
    const bool usingCanonical = autosaveKey(refreshedPath) == autosaveKey(canonicalAutosavePath());
    const bool refreshed = writeAutosave(originalPath);
    // A pre-existing directory or stale file at the canonical path is not
    // evidence of successful replacement. Preserve the source on failure or
    // if the failed canonical file has forced us into an alternate session path.
    if (refreshed && usingCanonical && autosaveKey(refreshedPath) != autosaveKey(autosaveFile)) {
        QFile::remove(autosaveFile);
        QFile::remove(autosaveFile + QStringLiteral(".json"));
    }
    m_recovery.clear();
    emit recoveryChanged();
    emit statusMessage(QStringLiteral("Recovered unsaved work. Save it to keep it."));
    return true;
}

void ProjectController::discardAutosave()
{
    const QString autosaveFile = m_recovery.value(QStringLiteral("autosavePath")).toString();
    if (!autosaveFile.isEmpty()) {
        if (QFile::remove(autosaveFile)) {
            QFile::remove(autosaveFile + QStringLiteral(".json"));
        } else {
            // Do not loop back to a backup we could not remove or remove its metadata alone.
            m_skippedAutosaves.insert(autosaveKey(autosaveFile));
            emit statusMessage(
                QStringLiteral("Could not discard the backup. It was left in place."));
        }
    }
    scanAutosaves();
}

void ProjectController::reportError(const QString& title, const Error& error)
{
    QString message = error.message;
    if (!error.detail.isEmpty()) {
        message += QStringLiteral("\n\nDetails: ") + error.detail;
    }
    qCWarning(lcUi).noquote() << title << "-" << error.toString();
    emit errorOccurred(title, message);
}

} // namespace ft::ui
