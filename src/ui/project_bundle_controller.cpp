// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "ui/project_bundle_controller.h"

#include "ui/project_controller.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QtConcurrent/QtConcurrentRun>

#include <atomic>
#include <mutex>
#include <utility>

namespace ft::ui {

struct ProjectBundleController::WorkState
{
    std::atomic_bool cancelled{false};
    std::mutex mutex;
    project_bundle::Progress progress;
    project_bundle::VerificationProgress verification;
};

namespace {

QString phaseName(project_bundle::Phase phase)
{
    switch (phase) {
    case project_bundle::Phase::Planning:
        return QStringLiteral("planning");
    case project_bundle::Phase::Copying:
        return QStringLiteral("copying");
    case project_bundle::Phase::Finalizing:
        return QStringLiteral("finalizing");
    case project_bundle::Phase::Verifying:
        return QStringLiteral("verifying");
    }
    return {};
}

QString displayBytes(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, 1);
}

bool validFolderName(const QString& name)
{
    static const QRegularExpression allowed(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_-]{0,79}$"));
    static const QRegularExpression reserved(
        QStringLiteral("^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])$"),
        QRegularExpression::CaseInsensitiveOption);
    return allowed.match(name).hasMatch() && !reserved.match(name).hasMatch();
}

} // namespace

ProjectBundleController::ProjectBundleController(ProjectController* project, QObject* parent)
    : QObject(parent)
    , m_project(project)
{
    m_timer.setInterval(100);
    connect(&m_timer, &QTimer::timeout, this, &ProjectBundleController::poll);
    connect(&m_watcher, &QFutureWatcherBase::finished, this, &ProjectBundleController::finished);
}

ProjectBundleController::~ProjectBundleController()
{
    if (m_work) {
        m_work->cancelled.store(true);
    }
    m_timer.stop();
    m_watcher.waitForFinished();
}

bool ProjectBundleController::reject(const QString& message)
{
    m_result = {{QStringLiteral("success"), false}, {QStringLiteral("message"), message}};
    emit stateChanged();
    return false;
}

bool ProjectBundleController::start(Work work, const QString& operation)
{
    if (m_busy) {
        return false;
    }
    m_work = std::make_shared<WorkState>();
    m_operation = operation;
    m_busy = true;
    m_cancelling = false;
    m_result.clear();
    m_progress.clear();
    const auto state = m_work;
    m_watcher.setFuture(QtConcurrent::run([state, work = std::move(work)] { return work(state); }));
    m_timer.start();
    emit stateChanged();
    poll();
    return true;
}

bool ProjectBundleController::createBundle(const QString& parentPath, const QString& folderName,
                                           bool usedOnly, bool verifyAfterCopy)
{
    if (m_busy) {
        return false;
    }
    const QString path = ProjectController::localPath(parentPath);
    if (!validFolderName(folderName) || !QFileInfo(path).isAbsolute() || !QFileInfo(path).isDir()) {
        return reject(QStringLiteral("Choose an existing parent folder and a new folder name "
                                     "using 1–80 letters, digits, hyphens or underscores."));
    }
    const QString destination = QDir::cleanPath(QDir(path).filePath(folderName));
    if (QFileInfo::exists(destination) || QFileInfo(destination).isSymLink()) {
        return reject(QStringLiteral("The bundle folder already exists."));
    }

    // The worker owns a value snapshot and never refers to live QObjects.
    const Project snapshot = m_project->project();
    return start(
        [snapshot, destination, usedOnly,
         verifyAfterCopy](const std::shared_ptr<WorkState>& state) -> Result<QVariantMap> {
            const auto bundle = project_bundle::create(
                snapshot, destination, project_bundle::Options{usedOnly, verifyAfterCopy},
                [state] { return state->cancelled.load(); },
                [state](const project_bundle::Progress& progress) {
                    const std::lock_guard guard(state->mutex);
                    state->progress = progress;
                });
            if (!bundle) {
                return bundle.error();
            }
            return QVariantMap{{QStringLiteral("directory"), bundle->directory},
                               {QStringLiteral("projectFile"), bundle->projectFile},
                               {QStringLiteral("files"), bundle->files},
                               {QStringLiteral("size"), displayBytes(bundle->bytes)},
                               {QStringLiteral("message"),
                                verifyAfterCopy
                                    ? QStringLiteral("Created and verified independent portable project.")
                                    : QStringLiteral("Created portable project (verification skipped).")}};
        },
        QStringLiteral("create"));
}

bool ProjectBundleController::estimateBundle(bool usedOnly)
{
    if (m_busy) {
        return false;
    }
    const Project snapshot = m_project->project();
    return start(
        [snapshot, usedOnly](const std::shared_ptr<WorkState>& state) -> Result<QVariantMap> {
            const auto estimate = project_bundle::plan(
                snapshot, project_bundle::Options{usedOnly},
                [state] { return state->cancelled.load(); });
            if (!estimate) {
                return estimate.error();
            }
            return QVariantMap{
                {QStringLiteral("files"), static_cast<int>(estimate->files.size())},
                {QStringLiteral("size"), displayBytes(estimate->bytes)},
                {QStringLiteral("bytes"), QString::number(estimate->bytes)},
                {QStringLiteral("excludedAssets"), estimate->excludedAssets},
                {QStringLiteral("message"),
                 QStringLiteral("Media estimate complete. No files were copied.")},
            };
        },
        QStringLiteral("estimate"));
}

bool ProjectBundleController::verifyBundle(const QString& path)
{
    if (m_busy) {
        return false;
    }
    const QString directory = ProjectController::localPath(path);
    if (!QFileInfo(directory).isAbsolute() || !QFileInfo(directory).isDir()) {
        return reject(QStringLiteral("Choose an existing portable project folder."));
    }
    return start(
        [directory](const std::shared_ptr<WorkState>& state) -> Result<QVariantMap> {
            const auto verified = project_bundle::verify(
                directory, [state] { return state->cancelled.load(); },
                [state](const project_bundle::VerificationProgress& progress) {
                    const std::lock_guard guard(state->mutex);
                    state->verification = progress;
                });
            if (!verified) {
                return verified.error();
            }
            return QVariantMap{
                {QStringLiteral("directory"), directory},
                {QStringLiteral("files"), verified->files},
                {QStringLiteral("size"), displayBytes(verified->bytes)},
                {QStringLiteral("matches"), verified->problems.isEmpty()},
                {QStringLiteral("projectMatches"), verified->projectMatches},
                {QStringLiteral("problems"), verified->problems},
                {QStringLiteral("message"), verified->problems.isEmpty()
                                                ? QStringLiteral("All recorded checksums match.")
                                                : QStringLiteral("Some recorded files differ.")}};
        },
        QStringLiteral("verify"));
}

void ProjectBundleController::cancel()
{
    if (!m_busy || !m_work || m_cancelling) {
        return;
    }
    m_work->cancelled.store(true);
    m_cancelling = true;
    emit stateChanged();
}

void ProjectBundleController::poll()
{
    if (!m_work) {
        return;
    }
    project_bundle::Progress progress;
    project_bundle::VerificationProgress verification;
    {
        const std::lock_guard guard(m_work->mutex);
        progress = m_work->progress;
        verification = m_work->verification;
    }
    if (m_operation == QLatin1String("verify")) {
        const double fraction =
            verification.totalBytes > 0
                ? static_cast<double>(verification.bytesProcessed) /
                      static_cast<double>(verification.totalBytes)
                : (verification.totalFiles > 0
                       ? static_cast<double>(verification.filesCompleted) /
                             static_cast<double>(verification.totalFiles)
                       : 0.0);
        const QVariantMap next{
            {QStringLiteral("operation"), m_operation},
            {QStringLiteral("phase"), verification.ready ? QStringLiteral("verifying")
                                                          : QStringLiteral("planning")},
            {QStringLiteral("ready"), verification.ready},
            {QStringLiteral("fraction"), fraction},
            {QStringLiteral("filesCompleted"), verification.filesCompleted},
            {QStringLiteral("totalFiles"), verification.totalFiles},
            {QStringLiteral("processed"), displayBytes(verification.bytesProcessed)},
            {QStringLiteral("read"), displayBytes(verification.bytesRead)},
            {QStringLiteral("total"), displayBytes(verification.totalBytes)},
        };
        if (next != m_progress) {
            m_progress = next;
            emit progressChanged();
        }
        return;
    }
    const bool verifying = progress.phase == project_bundle::Phase::Verifying;
    const double fraction =
        verifying ? (progress.totalVerificationBytes > 0
                         ? static_cast<double>(progress.bytesVerified) /
                               static_cast<double>(progress.totalVerificationBytes)
                         : (progress.totalVerificationFiles > 0
                                ? static_cast<double>(progress.filesVerified) /
                                      static_cast<double>(progress.totalVerificationFiles)
                                : 0.0))
                  : (progress.totalBytes > 0
                         ? static_cast<double>(progress.bytesCopied) /
                               static_cast<double>(progress.totalBytes)
                         : (progress.totalFiles > 0
                                ? static_cast<double>(progress.filesCompleted) /
                                      static_cast<double>(progress.totalFiles)
                                : 0.0));
    const QVariantMap next{
        {QStringLiteral("operation"), m_operation},
        {QStringLiteral("phase"), phaseName(progress.phase)},
        {QStringLiteral("fraction"), fraction},
        {QStringLiteral("filesCompleted"),
         verifying ? progress.filesVerified : progress.filesCompleted},
        {QStringLiteral("totalFiles"),
         verifying ? progress.totalVerificationFiles : progress.totalFiles},
        {QStringLiteral("copied"), displayBytes(progress.bytesCopied)},
        {QStringLiteral("total"), displayBytes(progress.totalBytes)},
        {QStringLiteral("verified"), displayBytes(progress.bytesVerified)},
        {QStringLiteral("verificationTotal"), displayBytes(progress.totalVerificationBytes)},
        {QStringLiteral("verificationReady"), progress.totalVerificationFiles > 0},
    };
    if (next != m_progress) {
        m_progress = next;
        emit progressChanged();
    }
}

void ProjectBundleController::finished()
{
    m_timer.stop();
    poll();
    const auto outcome = m_watcher.result();
    m_result = outcome ? *outcome
                       : QVariantMap{{QStringLiteral("message"), outcome.error().toString()},
                                     {QStringLiteral("cancelled"),
                                      outcome.error().code == ErrorCode::Cancelled}};
    m_result[QStringLiteral("operation")] = m_operation;
    m_result[QStringLiteral("success")] = outcome.ok();
    m_work.reset();
    m_busy = false;
    m_cancelling = false;
    emit stateChanged();
}

} // namespace ft::ui
