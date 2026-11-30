// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/relink_review_controller.h"

#include "media/media_probe.h"
#include "ui/media_controller.h"
#include "ui/project_controller.h"

#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace ft::ui {

namespace {

QString normalized(const QString& input)
{
    return ProjectController::localPath(input);
}

QString csvCell(QString value)
{
    const QString start = value.trimmed();
    // Formula injection is possible even when a CSV field is quoted.
    if (!start.isEmpty() && QStringLiteral("=+-@").contains(start.front())) {
        value.prepend(QLatin1Char('\''));
    }
    if (!value.isEmpty() &&
        (value.front() == QLatin1Char('\t') || value.front() == QLatin1Char('\n') ||
         value.front() == QLatin1Char('\r'))) {
        value.prepend(QLatin1Char('\''));
    }
    value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + value + QLatin1Char('"');
}

QString csvRow(const QStringList& values)
{
    QStringList quoted;
    for (const QString& value : values) {
        quoted.append(csvCell(value));
    }
    return quoted.join(QLatin1Char(','));
}

QString boolText(bool value)
{
    return value ? QStringLiteral("yes") : QStringLiteral("no");
}

QString prettyBytes(qint64 bytes)
{
    constexpr qint64 kKiB = 1024;
    constexpr qint64 kMiB = 1024 * kKiB;
    constexpr qint64 kGiB = 1024 * kMiB;
    if (bytes < kKiB) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < kMiB) {
        return QStringLiteral("%1 KiB").arg(QString::number(bytes / double(kKiB), 'f', 1));
    }
    if (bytes < kGiB) {
        return QStringLiteral("%1 MiB").arg(QString::number(bytes / double(kMiB), 'f', 1));
    }
    return QStringLiteral("%1 GiB").arg(QString::number(bytes / double(kGiB), 'f', 2));
}

QString issueText(const media::relink_review::Candidate& candidate)
{
    return candidate.warnings.join(QStringLiteral("; "));
}

} // namespace

RelinkReviewController::RelinkReviewController(ProjectController* project,
                                               MediaController* media, QObject* parent)
    : QObject(parent)
    , m_project(project)
    , m_media(media)
{
    connect(m_project, &ProjectController::documentReplaced, this, [this] {
        // Project replacement invalidates all worker results and prior choices.
        invalidate();
    });
}

RelinkReviewController::~RelinkReviewController()
{
    if (m_cancel) {
        m_cancel->store(true);
    }
    ++m_generation;
}

int RelinkReviewController::remainingCount() const
{
    if (!m_report) {
        return 0;
    }
    int count = 0;
    for (const auto& entry : m_report->entries) {
        if (m_applied.contains(entry.assetId)) {
            continue;
        }
        const bool hasChoice = std::any_of(
            entry.candidates.begin(), entry.candidates.end(),
            [](const auto& candidate) { return candidate.compatible; });
        if (hasChoice) {
            ++count;
        }
    }
    return count;
}

void RelinkReviewController::setBusy(bool value)
{
    if (m_busy == value) {
        return;
    }
    m_busy = value;
    emit busyChanged();
}

void RelinkReviewController::setFailure(const QString& message)
{
    m_error = message;
    m_status = message;
    emit reviewChanged();
    emit errorOccurred(QStringLiteral("Media relink review"), message);
}

void RelinkReviewController::invalidate()
{
    if (m_cancel) {
        m_cancel->store(true);
    }
    ++m_generation;
    m_cancel.reset();
    m_report.reset();
    m_applied.clear();
    m_entries.clear();
    m_summary.clear();
    m_error.clear();
    m_status.clear();
    m_folder.clear();
    setBusy(false);
    emit reviewChanged();
}

void RelinkReviewController::clear()
{
    invalidate();
}

void RelinkReviewController::cancel()
{
    if (!m_busy) {
        return;
    }
    if (m_cancel) {
        m_cancel->store(true);
    }
    m_status = QStringLiteral("Cancelling the relink review…");
    emit reviewChanged();
}

bool RelinkReviewController::scanFolder(const QString& pathOrUrl)
{
    if (m_busy) {
        setFailure(QStringLiteral("Finish or cancel the current review first."));
        return false;
    }
    const QString directory = normalized(pathOrUrl);
    const QFileInfo root(directory);
    if (directory.isEmpty() || !root.isDir() || !root.isReadable() ||
        root.isSymLink()) {
        setFailure(QStringLiteral("Choose a readable local folder, not a symbolic link."));
        return false;
    }
    invalidate();
    const Project snapshot = m_project->project();
    m_folder = root.absoluteFilePath();
    m_status = QStringLiteral("Scanning source filenames and checking compatibility…");
    m_error.clear();
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const auto cancelled = m_cancel;
    const quint64 generation = m_generation;
    setBusy(true);
    emit reviewChanged();

    // Workers only access immutable value snapshots, never QObject pointers.
    auto* watcher =
        new QFutureWatcher<Result<media::relink_review::Report>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher, generation] {
                const auto result = watcher->result();
                watcher->deleteLater();
                if (generation != m_generation) {
                    return;
                }
                m_cancel.reset();
                setBusy(false);
                if (!result) {
                    m_report.reset();
                    m_status.clear();
                    m_error = result.error().message;
                    emit reviewChanged();
                    if (result.error().code != ErrorCode::Cancelled) {
                        emit errorOccurred(QStringLiteral("Media relink review"),
                                           result.error().message);
                    }
                    return;
                }
                if (result->projectId != m_project->project().id()) {
                    setFailure(QStringLiteral("The project changed during the scan."));
                    return;
                }
                publishResult(*result);
            });
    watcher->setFuture(QtConcurrent::run([snapshot, directory, cancelled] {
        return media::relink_review::scan(
            snapshot, directory, {},
            [cancelled] { return cancelled->load(); });
    }));
    return true;
}

void RelinkReviewController::publishResult(media::relink_review::Report result)
{
    m_report = std::move(result);
    m_applied.clear();
    m_error.clear();
    const int compatible = m_report->compatibleChoices;
    const int missing = m_report->missingAssets;
    if (missing == 0) {
        m_status = QStringLiteral("No missing source media was detected.");
    } else if (compatible == 0) {
        m_status = QStringLiteral("No compatible replacements were found in that folder.");
    } else {
        m_status = QStringLiteral("Found %1 compatible choice(s) for %2 missing media item(s).")
                       .arg(compatible)
                       .arg(missing);
    }
    if (m_report->truncated) {
        m_status += QStringLiteral(" The scan was incomplete.");
    }
    rebuildView();
    emit statusMessage(m_status);
}

bool RelinkReviewController::ownsCurrentProject() const
{
    return m_report && m_report->projectId == m_project->project().id();
}

void RelinkReviewController::rebuildView()
{
    if (!m_report) {
        m_entries.clear();
        m_summary.clear();
        emit reviewChanged();
        return;
    }
    const QJsonObject result = media::relink_review::toJson(*m_report);
    m_summary = result.value(QStringLiteral("summary")).toObject().toVariantMap();
    m_summary.insert(QStringLiteral("appliedCount"), m_applied.size());
    m_summary.insert(QStringLiteral("remainingCount"), remainingCount());
    m_summary.insert(QStringLiteral("bytesProbed"), m_report->probedFiles);
    QVariantList rows;
    for (const QJsonValue& value : result.value(QStringLiteral("entries")).toArray()) {
        QVariantMap row = value.toObject().toVariantMap();
        const Id id = row.value(QStringLiteral("assetId")).toString();
        const bool applied = m_applied.contains(id);
        row.insert(QStringLiteral("applied"), applied);
        const MediaAsset* live = m_project->project().asset(id);
        const bool stillMissing =
            live && (live->status == MediaStatus::Missing ||
                     !QFileInfo(live->filePath).isFile());
        row.insert(QStringLiteral("stillMissing"), stillMissing);
        row.insert(QStringLiteral("readOnly"), !stillMissing || applied);
        int compatible = 0;
        for (const QVariant& choice : row.value(QStringLiteral("candidates")).toList()) {
            if (choice.toMap().value(QStringLiteral("compatible")).toBool()) {
                ++compatible;
            }
        }
        row.insert(QStringLiteral("compatibleChoices"), compatible);
        rows.append(row);
    }
    m_entries = std::move(rows);
    emit reviewChanged();
}

QVariantMap RelinkReviewController::inspectCandidate(const QString& assetId,
                                                      const QString& pathOrUrl) const
{
    QVariantMap view;
    if (!ownsCurrentProject()) {
        view.insert(QStringLiteral("error"),
                    QStringLiteral("Scan the current project before choosing a file."));
        return view;
    }
    const QString path = normalized(pathOrUrl);
    const auto choice = media::relink_review::findCandidate(*m_report, assetId, path);
    if (!choice) {
        view.insert(QStringLiteral("error"), QStringLiteral("Candidate is not in this review."));
        return view;
    }
    view.insert(QStringLiteral("name"), choice->filename);
    view.insert(QStringLiteral("path"), choice->path);
    view.insert(QStringLiteral("score"), choice->score);
    view.insert(QStringLiteral("compatible"), choice->compatible);
    view.insert(QStringLiteral("warnings"), choice->warnings);
    view.insert(QStringLiteral("evidence"), choice->reasons);
    view.insert(QStringLiteral("fileSize"), prettyBytes(choice->bytes));
    view.insert(QStringLiteral("codec"), choice->probed.videoCodec.isEmpty()
                                      ? choice->probed.audioCodec
                                      : choice->probed.videoCodec);
    const auto validation =
        media::relink_review::validateChoice(m_project->project(), *m_report,
                                             assetId, path);
    view.insert(QStringLiteral("ready"), static_cast<bool>(validation));
    if (!validation) {
        view.insert(QStringLiteral("error"), validation.error().message);
    }
    return view;
}

bool RelinkReviewController::relinkCandidate(const QString& assetId,
                                              const QString& pathOrUrl)
{
    if (m_busy || !ownsCurrentProject()) {
        setFailure(QStringLiteral("The review is not ready for applying changes."));
        return false;
    }
    if (m_applied.contains(assetId)) {
        setFailure(QStringLiteral("This asset was already relinked. Undo to change it again."));
        return false;
    }
    const QString path = normalized(pathOrUrl);
    const auto valid =
        media::relink_review::validateChoice(m_project->project(), *m_report,
                                             assetId, path);
    if (!valid) {
        setFailure(valid.error().message);
        return false;
    }
    // Existing UI command re-probes and validates source limits before
    // updating the media bin; one explicit selection produces one Undo entry.
    if (!m_media->relink(assetId, path)) {
        setFailure(QStringLiteral("The replacement was rejected. Rescan the source folder."));
        return false;
    }
    m_applied.insert(assetId);
    m_error.clear();
    m_status = QStringLiteral("Relinked %1; Undo can restore the previous source.")
                   .arg(QFileInfo(path).fileName());
    rebuildView();
    emit statusMessage(m_status);
    return true;
}

int RelinkReviewController::applyUniqueCandidates()
{
    if (m_busy || !ownsCurrentProject() || m_report->truncated) {
        setFailure(QStringLiteral("Finish a complete scan before applying unique candidates."));
        return 0;
    }
    // Copy selection first: relinkCandidate emits signals and may lead to
    // immediate callbacks that inspect the same plan.
    QList<QPair<Id, QString>> choices;
    for (const auto& entry : m_report->entries) {
        if (entry.state != media::relink_review::MatchState::Unique ||
            m_applied.contains(entry.assetId)) {
            continue;
        }
        const media::relink_review::Candidate* compatible = nullptr;
        int count = 0;
        for (const auto& candidate : entry.candidates) {
            if (candidate.compatible && !candidate.sharedWithAnotherAsset) {
                compatible = &candidate;
                ++count;
            }
        }
        if (count == 1 && compatible) {
            choices.append({entry.assetId, compatible->path});
        }
    }
    int applied = 0;
    for (const auto& [id, path] : choices) {
        if (!ownsCurrentProject()) {
            break;
        }
        if (relinkCandidate(id, path)) {
            ++applied;
        }
    }
    if (applied > 0) {
        m_status = QStringLiteral("Relinked %1 uniquely matched source(s). Every change is undoable.")
                       .arg(applied);
        emit reviewChanged();
        emit statusMessage(m_status);
    }
    return applied;
}

bool RelinkReviewController::copySummary()
{
    if (!ownsCurrentProject()) {
        setFailure(QStringLiteral("Run a scan before copying its summary."));
        return false;
    }
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (!clipboard) {
        return false;
    }
    clipboard->setText(media::relink_review::describe(*m_report));
    m_status = QStringLiteral("Copied a path-free summary of the review.");
    emit reviewChanged();
    return true;
}

QString RelinkReviewController::approvedExportPath(const QString& pathOrUrl) const
{
    const QString path = normalized(pathOrUrl);
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo target(path);
    if (target.exists() || target.isSymLink() || !target.dir().exists()) {
        return {};
    }
    // A report is never allowed to replace the active project or a source
    // asset. Existing files are excluded independently by NewOnly on open.
    if (m_project->hasFilePath() &&
        canonicalMediaKey(path) == canonicalMediaKey(m_project->filePath())) {
        return {};
    }
    for (const MediaAsset& asset : m_project->project().media()) {
        if (canonicalMediaKey(path) == canonicalMediaKey(asset.filePath)) {
            return {};
        }
    }
    return target.absoluteFilePath();
}

bool RelinkReviewController::writeNewFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        setFailure(QStringLiteral("Choose a new report filename in a writable folder."));
        return false;
    }
    if (file.write(bytes) != bytes.size() || !file.flush()) {
        file.close();
        QFile::remove(path);
        setFailure(QStringLiteral("Could not finish writing the review report."));
        return false;
    }
    file.close();
    return true;
}

bool RelinkReviewController::exportJson(const QString& pathOrUrl, bool includePaths)
{
    if (!ownsCurrentProject() || m_busy) {
        setFailure(QStringLiteral("Run a review before exporting its report."));
        return false;
    }
    const QString path = approvedExportPath(pathOrUrl);
    if (path.isEmpty() || QFileInfo(path).suffix().compare(
                              QStringLiteral("json"), Qt::CaseInsensitive) != 0) {
        setFailure(QStringLiteral("Choose a new .json filename outside project and media files."));
        return false;
    }
    const QByteArray bytes =
        QJsonDocument(media::relink_review::toJson(*m_report, includePaths))
            .toJson(QJsonDocument::Indented);
    if (!writeNewFile(path, bytes)) {
        return false;
    }
    m_error.clear();
    m_status = QStringLiteral("Exported the relink review to %1.")
                   .arg(QFileInfo(path).fileName());
    emit statusMessage(m_status);
    emit reviewChanged();
    return true;
}

bool RelinkReviewController::exportCsv(const QString& pathOrUrl, bool includePaths)
{
    if (!ownsCurrentProject() || m_busy) {
        setFailure(QStringLiteral("Run a review before exporting its report."));
        return false;
    }
    const QString path = approvedExportPath(pathOrUrl);
    if (path.isEmpty() || QFileInfo(path).suffix().compare(
                              QStringLiteral("csv"), Qt::CaseInsensitive) != 0) {
        setFailure(QStringLiteral("Choose a new .csv filename outside project and media files."));
        return false;
    }
    QStringList lines;
    lines << csvRow({QStringLiteral("Asset ID"), QStringLiteral("Source name"),
                     QStringLiteral("Media kind"), QStringLiteral("Clip uses"),
                     QStringLiteral("Status"), QStringLiteral("Candidate name"),
                     QStringLiteral("Compatibility"), QStringLiteral("Match score"),
                     QStringLiteral("Size bytes"), QStringLiteral("Evidence"),
                     QStringLiteral("Warnings"),
                     includePaths ? QStringLiteral("Candidate path")
                                  : QStringLiteral("Path omitted")});
    for (const auto& entry : m_report->entries) {
        if (entry.candidates.empty()) {
            lines << csvRow({entry.assetId, entry.label, mediaKindToString(entry.kind),
                             QString::number(entry.clipUses),
                             media::relink_review::stateName(entry.state),
                             QString(), QString(), QString(), QString(),
                             QString(), entry.message, QString()});
        }
        for (const auto& candidate : entry.candidates) {
            lines << csvRow({entry.assetId, entry.label, mediaKindToString(entry.kind),
                             QString::number(entry.clipUses),
                             media::relink_review::stateName(entry.state),
                             candidate.filename, boolText(candidate.compatible),
                             QString::number(candidate.score),
                             QString::number(candidate.bytes),
                             candidate.reasons.join(QStringLiteral("; ")),
                             issueText(candidate),
                             includePaths ? candidate.path : QString()});
        }
    }
    const QByteArray payload = (lines.join(QStringLiteral("\r\n")) +
                                QStringLiteral("\r\n")).toUtf8();
    if (!writeNewFile(path, payload)) {
        return false;
    }
    m_error.clear();
    m_status = QStringLiteral("Exported the spreadsheet-safe relink review.");
    emit reviewChanged();
    emit statusMessage(m_status);
    return true;
}

} // namespace ft::ui
