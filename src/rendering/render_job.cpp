// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "rendering/render_job.h"

#include "core/logging.h"
#include "project/project_serializer.h"
#include "rendering/render_protocol.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QUuid>

namespace ft::rendering {

bool RenderJob::canTransition(State from, State to)
{
    switch (from) {
    case State::Idle:
        return to == State::Starting;
    case State::Starting:
        return to == State::Running || to == State::Cancelling || to == State::Failed;
    case State::Running:
        return to == State::Cancelling || to == State::Succeeded || to == State::Failed;
    case State::Cancelling:
        return to == State::Cancelled || to == State::Succeeded || to == State::Failed;
    case State::Succeeded:
    case State::Failed:
    case State::Cancelled:
        return to == State::Starting;
    }
    return false;
}

bool RenderJob::isFinished(State state)
{
    return state == State::Succeeded || state == State::Failed || state == State::Cancelled;
}

RenderJob::RenderJob(QString helperProgram, QObject* parent)
    : QObject(parent)
    , m_helperProgram(std::move(helperProgram))
{
    m_killTimer.setSingleShot(true);
    m_killTimer.setInterval(10'000);
    connect(&m_killTimer, &QTimer::timeout, this, [this] {
        if (m_process && m_process->state() != QProcess::NotRunning) {
            qCWarning(lcRender) << "Render helper did not stop in time; killing it";
            // Remember that this CrashExit was deliberately caused by our
            // cancellation watchdog, not by a native decoder/encoder failure.
            m_cancelKillIssued = true;
            m_process->kill();
        }
    });
}

RenderJob::~RenderJob()
{
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(3000);
    }
    // Never delete an in-use file: if the child did not actually stop, leave the
    // partial file untouched. Otherwise clean up only this job's random token.
    if ((!m_process || m_process->state() == QProcess::NotRunning) && m_state != State::Succeeded) {
        removeOwnedPartialOutput();
    }
}

void RenderJob::removeOwnedPartialOutput()
{
    // A random filename alone does not prove ownership. The helper may have
    // refused an existing file at that exact path before it could reserve it.
    if (!m_ownsPartialOutput) {
        return;
    }
    m_ownsPartialOutput = false;
    const QFileInfo partial(m_partialOutputPath);
    if (partial.isFile() && !partial.isSymLink() && !QFile::remove(m_partialOutputPath)) {
        qCWarning(lcRender) << "Could not remove this export's partial output:"
                            << m_partialOutputPath;
    }
}

void RenderJob::setState(State state)
{
    if (state == m_state) {
        return;
    }
    if (!canTransition(m_state, state)) {
        qCWarning(lcRender) << "Ignoring invalid render state transition" << int(m_state) << "->"
                            << int(state);
        return;
    }
    m_state = state;
    if (isFinished(state)) {
        m_finalElapsed = m_elapsed.isValid() ? m_elapsed.elapsed() : 0;
        m_killTimer.stop();
        m_snapshotDir.reset();
    }
    emit stateChanged(state);
    if (isFinished(state)) {
        emit finished(state);
    }
}

void RenderJob::fail(const QString& message, const QString& detail)
{
    // Keep the first actionable failure message, but always retain the final
    // process diagnostics (including exit status and bounded stderr).
    if (m_errorMessage.isEmpty()) {
        m_errorMessage = message;
    }
    if (!detail.isEmpty()) {
        m_errorDetail = detail;
    }
    setState(State::Failed);
}

Status RenderJob::start(const Project& project, const ExportSettings& settings,
                        const QString& projectFilePath)
{
    if (!canTransition(m_state, State::Starting)) {
        return makeError(ErrorCode::Conflict, QStringLiteral("An export is already running."));
    }
    if (const Status valid = validateExport(settings, project, projectFilePath); !valid) {
        return valid;
    }
    if (!QFileInfo(m_helperProgram).isExecutable()) {
        return makeError(ErrorCode::NotFound,
                         QStringLiteral("The render helper is missing from this installation."),
                         m_helperProgram);
    }
    auto snapshotDir = std::make_unique<QTemporaryDir>();
    if (!snapshotDir->isValid()) {
        return makeError(ErrorCode::Io,
                         QStringLiteral("Could not create a temporary folder for the export."));
    }
    const QString snapshot = snapshotDir->filePath(QStringLiteral("render.ftproj"));
    if (const Status saved = project_format::saveToFile(project, snapshot); !saved) {
        return saved;
    }

    m_snapshotDir = std::move(snapshotDir);
    m_settings = settings;
    const QString token = QUuid::createUuid().toString(QUuid::Id128);
    m_renderToken = token;
    m_ownsPartialOutput = false;
    const QFileInfo outputInfo(settings.outputPath);
    m_partialOutputPath =
        QDir(outputInfo.absolutePath())
            .filePath(QStringLiteral(".%1.%2.part.mp4").arg(outputInfo.completeBaseName(), token));
    m_framesDone = 0;
    const auto outputRate = outputFrameRate(settings, project.settings());
    const auto bounds =
        outputRate ? resolveExportFrameBounds(settings, project.timeline().duration(),
                                              project.settings().frameRate, *outputRate)
                   : Result<ExportFrameBounds>(makeError(
                         ErrorCode::OutOfRange, QStringLiteral("Invalid export frame rate.")));
    m_totalFrames = bounds ? bounds->outputLength() : 0;
    m_lastLoggedProgressBucket = -1;
    m_encoder.clear();
    m_errorMessage.clear();
    m_errorDetail.clear();
    m_buffer.clear();
    m_stderrTail.clear();
    m_discardingOversizedLine = false;
    m_sawStarted = false;
    m_startedTotalMatchesExpected = false;
    m_sawFinished = false;
    m_cancelSent = false;
    m_cancelKillIssued = false;
    m_finalElapsed = -1;
    m_elapsed.start();
    m_lastAdvance.start();

    QStringList arguments{QStringLiteral("--project"),
                          snapshot,
                          QStringLiteral("--output"),
                          settings.outputPath,
                          QStringLiteral("--short-side"),
                          QString::number(settings.shortSide),
                          QStringLiteral("--crf"),
                          QString::number(settings.crf),
                          QStringLiteral("--preset"),
                          settings.speedPreset,
                          QStringLiteral("--audio-bitrate"),
                          QString::number(settings.audioBitrateKbps),
                          QStringLiteral("--fps"),
                          settings.frameRate,
                          QStringLiteral("--start-frame"),
                          QString::number(settings.rangeStartFrame),
                          QStringLiteral("--end-frame=%1").arg(settings.rangeEndFrame),
                          QStringLiteral("--render-token"),
                          token,
                          QStringLiteral("--watch-stdin")};
    if (settings.customWidth != 0) {
        arguments << QStringLiteral("--width") << QString::number(settings.customWidth);
    }
    arguments << (settings.protectExistingOutput ? QStringLiteral("--refuse-existing-output")
                                                 : QStringLiteral("--replace-existing-output"));
    if (!settings.includeAudio) {
        arguments << QStringLiteral("--no-audio");
    }
    if (settings.avoidUpscaling) {
        arguments << QStringLiteral("--no-upscale");
    }

    m_process = std::make_unique<QProcess>();
    m_process->setProgram(m_helperProgram);
    m_process->setArguments(arguments); // passed as a list: no shell, no quoting issues
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_process.get(), &QProcess::readyReadStandardOutput, this, &RenderJob::onReadyRead);
    connect(m_process.get(), &QProcess::readyReadStandardError, this,
            &RenderJob::drainStandardError);
    connect(m_process.get(), &QProcess::started, this, [this] {
        if (m_state == State::Starting) {
            setState(State::Running);
        }
        // Cancel may have been requested synchronously from the Starting
        // stateChanged signal, before QProcess had a writable stdin pipe.
        sendPendingCancel();
    });
    connect(m_process.get(), &QProcess::finished, this, &RenderJob::onProcessFinished);
    connect(m_process.get(), &QProcess::errorOccurred, this, &RenderJob::onProcessError);

    setState(State::Starting);
    qCInfo(lcRender) << "Starting render helper for" << settings.outputPath;
    m_process->start(QIODevice::ReadWrite);
    emit progressChanged();
    return {};
}

void RenderJob::sendPendingCancel()
{
    if (m_state != State::Cancelling || m_cancelSent || !m_process ||
        m_process->state() != QProcess::Running) {
        return;
    }
    m_cancelSent = true;
    m_process->write("cancel\n");
    m_process->closeWriteChannel();
    m_killTimer.start();
}

void RenderJob::cancel()
{
    if (m_state != State::Starting && m_state != State::Running) {
        return;
    }
    setState(State::Cancelling);
    // When requested during startup, defer writing until QProcess::started.
    // Never lose an early cancel merely because the child was NotRunning.
    sendPendingCancel();
}

double RenderJob::progress() const
{
    if (m_state == State::Succeeded) {
        return 1.0;
    }
    if (m_totalFrames <= 0) {
        return 0.0;
    }
    return std::clamp(static_cast<double>(m_framesDone) / static_cast<double>(m_totalFrames), 0.0,
                      1.0);
}

qint64 RenderJob::millisecondsWithoutProgress() const
{
    if ((m_state != State::Starting && m_state != State::Running) || !m_lastAdvance.isValid()) {
        return 0;
    }
    return m_lastAdvance.elapsed();
}

bool RenderJob::finalizing() const
{
    return m_state == State::Running && encodingStarted() && m_totalFrames > 0 &&
           m_framesDone == m_totalFrames && m_errorMessage.isEmpty();
}

qint64 RenderJob::elapsedMilliseconds() const
{
    if (m_finalElapsed >= 0) {
        return m_finalElapsed;
    }
    return m_elapsed.isValid() ? m_elapsed.elapsed() : 0;
}

double RenderJob::framesPerSecond() const
{
    const qint64 ms = elapsedMilliseconds();
    if (ms < 1000 || m_framesDone <= 0 || m_state != State::Running) {
        return 0.0;
    }
    return static_cast<double>(m_framesDone) * 1000.0 / static_cast<double>(ms);
}

qint64 RenderJob::remainingMilliseconds() const
{
    const double done = progress();
    if (m_state != State::Running || done < 0.02) {
        return -1;
    }
    const auto elapsed = static_cast<double>(elapsedMilliseconds());
    return static_cast<qint64>(elapsed / done - elapsed);
}

void RenderJob::onReadyRead()
{
    // Avoid readAllStandardOutput(): a native library may flood stdout with a very
    // long, unframed diagnostic line, allocating the whole burst in the editor.
    // Read fixed-size chunks and drop oversized lines before reading more data.
    constexpr qint64 kReadChunkBytes = 16'384;
    while (m_process->bytesAvailable() > 0) {
        const QByteArray chunk = m_process->read(kReadChunkBytes);
        if (chunk.isEmpty()) {
            break;
        }
        m_buffer += chunk;
        qsizetype newline = -1;
        while ((newline = m_buffer.indexOf('\n')) >= 0) {
            // Skip the rest of a line whose earlier fragments exceeded the limit.
            if (!m_discardingOversizedLine && newline <= protocol::kMaxEventBytes) {
                if (const auto event = protocol::decode(m_buffer.left(newline))) {
                    handleEvent(*event);
                }
            }
            m_buffer.remove(0, newline + 1);
            m_discardingOversizedLine = false;
        }
        if (m_buffer.size() > protocol::kMaxEventBytes) {
            // Drop the unframed line in bounded space and discard any fragments
            // until the following newline, without poisoning later protocol events.
            m_buffer.clear();
            m_discardingOversizedLine = true;
        }
    }
}

void RenderJob::handleEvent(const QJsonObject& event)
{
    const QString type = event.value(QLatin1String("event")).toString();
    if (type == QLatin1String("reserved")) {
        if (!m_renderToken.isEmpty() &&
            event.value(QLatin1String("token")).toString() == m_renderToken) {
            m_ownsPartialOutput = true;
        } else {
            qCWarning(lcRender) << "Ignored renderer reservation with unexpected token";
        }
    } else if (type == QLatin1String("started")) {
        const auto total = protocol::frameCount(event.value(QLatin1String("total")));
        if (!total || *total == 0 || m_sawStarted) {
            qCWarning(lcRender) << "Ignored invalid or duplicate renderer started event";
            return;
        }
        m_sawStarted = true;
        // start() already calculated the exact output length from the frozen
        // project and export FPS. Never let a child with a different total
        // certify a successful export just by sending "finished" and exiting 0.
        m_startedTotalMatchesExpected = *total == m_totalFrames;
        if (!m_startedTotalMatchesExpected) {
            qCWarning(lcRender) << "Renderer started with unexpected frame total" << *total
                                << "(expected" << m_totalFrames << ")";
        }
        // Keep our validated total, not the child's contradictory value.
        // Its later progress updates will be rejected by the existing
        // expected-total check and cannot falsely reach 100%.
        m_encoder = event.value(QLatin1String("encoder")).toString();
        if (m_startedTotalMatchesExpected) {
            m_lastAdvance.restart();
        }
        qCInfo(lcRender) << "Render helper started with encoder" << m_encoder << "and" << *total
                         << "reported output frames";
        emit progressChanged();
    } else if (type == QLatin1String("progress")) {
        const auto frame = protocol::frameCount(event.value(QLatin1String("frame")));
        const auto total = protocol::frameCount(event.value(QLatin1String("total")));
        // Once started, the render has a fixed output frame count. Native
        // helper bugs must not make progress jump backward or rewrite that
        // count halfway through an export (which also distorts the ETA).
        if (!m_sawStarted || !m_startedTotalMatchesExpected || m_sawFinished ||
            !m_errorMessage.isEmpty() || !frame || !total || *total == 0 || *frame > *total ||
            *total != m_totalFrames || *frame < m_framesDone) {
            qCWarning(lcRender) << "Ignored out-of-order or invalid renderer progress counts";
            return;
        }
        if (*frame > m_framesDone) {
            m_lastAdvance.restart();
        }
        m_framesDone = *frame;
        // Keep the last known export position in the editor's persistent log.
        // A sudden Windows process termination cannot run Qt shutdown handlers,
        // but the next startup can still correlate its timestamp with this marker.
        if (m_totalFrames > 0 && (m_state == State::Running || m_state == State::Starting)) {
            const int bucket = static_cast<int>(progress() * 10.0);
            if (bucket > m_lastLoggedProgressBucket) {
                m_lastLoggedProgressBucket = bucket;
                qCInfo(lcRender) << "Export progress" << bucket * 10 << "%" << m_framesDone << "/"
                                 << m_totalFrames << "frames";
            }
        }
        emit progressChanged();
    } else if (type == QLatin1String("finished")) {
        // A zero-exit helper cannot certify a completed export without ever
        // reporting a valid start. Otherwise a stale, nonempty destination
        // could be mistaken for a newly rendered file.
        // Once the helper has reported an error or a contradictory completion,
        // later events cannot restore a successful state or fabricate 100%.
        if (!m_errorMessage.isEmpty()) {
            return;
        }
        if (!m_sawStarted) {
            qCWarning(lcRender) << "Rejected renderer completion without a valid start event";
            m_errorMessage = QStringLiteral("The renderer did not confirm a valid start.");
            return;
        }
        if (!m_startedTotalMatchesExpected) {
            qCWarning(lcRender) << "Rejected renderer completion with an incorrect frame count";
            m_errorMessage =
                QStringLiteral("The renderer did not confirm the expected output frame count.");
            return;
        }
        // A zero-exit helper must identify the exact requested destination. An
        // unrelated or malformed finished event cannot certify a stale MP4.
        const QString reportedPath = event.value(QLatin1String("output")).toString();
        const QFileInfo reportedFile(reportedPath);
        const QString expectedPath = QFileInfo(m_settings.outputPath).absoluteFilePath();
#ifdef Q_OS_WIN
        constexpr Qt::CaseSensitivity pathCase = Qt::CaseInsensitive;
#else
        constexpr Qt::CaseSensitivity pathCase = Qt::CaseSensitive;
#endif
        if (reportedPath.isEmpty() || !reportedFile.isAbsolute() ||
            reportedFile.absoluteFilePath().compare(expectedPath, pathCase) != 0) {
            qCWarning(lcRender) << "Rejected renderer completion for an unexpected output path";
            m_errorMessage = QStringLiteral("The renderer did not confirm the requested output.");
            return;
        }
        m_sawFinished = true;
        m_framesDone = m_totalFrames;
        emit progressChanged();
    } else if (type == QLatin1String("error")) {
        // An explicit error event is terminal evidence even if its message is
        // malformed or empty. Preserve the first error and do not let a later
        // empty event erase it before an apparently successful exit.
        if (m_errorMessage.isEmpty()) {
            const QString message = event.value(QLatin1String("message")).toString().trimmed();
            m_errorMessage = message.isEmpty()
                                 ? QStringLiteral("The renderer reported an unspecified error.")
                                 : message;
            m_errorDetail = event.value(QLatin1String("detail")).toString();
        }
    }
}

void RenderJob::drainStandardError()
{
    if (!m_process) {
        return;
    }
    // QProcess::readAllStandardError() copies the entire buffered burst, which can
    // be many MiB if the helper or FFmpeg becomes noisy. Read fixed-size chunks and
    // retain only the last 16 KiB, including on process shutdown.
    constexpr qint64 kReadChunkBytes = 16'384;
    constexpr qsizetype kMaxStderrBytes = 16'384;
    const QProcess::ProcessChannel previous = m_process->readChannel();
    m_process->setReadChannel(QProcess::StandardError);
    QByteArray lastForLog;
    while (m_process->bytesAvailable() > 0) {
        const QByteArray chunk = m_process->read(kReadChunkBytes);
        if (chunk.isEmpty()) {
            break;
        }
        m_stderrTail += chunk;
        if (m_stderrTail.size() > kMaxStderrBytes) {
            m_stderrTail.remove(0, m_stderrTail.size() - kMaxStderrBytes);
        }
        // Emit only one bounded debug excerpt per signal, not a log line per chunk.
        lastForLog = chunk.right(1024);
    }
    m_process->setReadChannel(previous);
    if (!lastForLog.isEmpty()) {
        qCDebug(lcRender).noquote() << "helper:" << QString::fromUtf8(lastForLog).trimmed();
    }
}

void RenderJob::onProcessFinished(int exitCode, QProcess::ExitStatus status)
{
    onReadyRead();        // drain remaining protocol events
    drainStandardError(); // final stderr may arrive without another readyRead signal
    if (isFinished(m_state)) {
        return;
    }
    if (status == QProcess::NormalExit && exitCode == protocol::Success && m_sawFinished &&
        m_errorMessage.isEmpty()) {
        // A helper may emit a finished event and exit zero even if publishing
        // the destination fails or it writes an empty file. Do not show a
        // successful editor export without the requested final output.
        const QFileInfo output(m_settings.outputPath);
        if (output.isFile() && !output.isSymLink() && output.size() > 0) {
            setState(State::Succeeded);
        } else {
            removeOwnedPartialOutput();
            fail(QStringLiteral("The renderer reported success but produced no usable MP4 file."),
                 output.isFile() ? QStringLiteral("The final MP4 file is empty.")
                                 : QStringLiteral("The final MP4 file is missing."));
        }
    } else if (m_state == State::Cancelling && m_errorMessage.isEmpty() &&
               ((status == QProcess::NormalExit && exitCode == protocol::Cancelled) ||
                (m_cancelKillIssued && status == QProcess::CrashExit))) {
        // A Cancelled exit is only authoritative after the editor requested it.
        // An unsolicited exit 3 is a renderer failure, and a helper's explicit
        // error event takes precedence even if it later exits with code 3.
        // Only a clean cooperative cancellation or our watchdog kill qualifies.
        // Preserve actionable error messages and native exit codes otherwise.
        // The process has exited. Clean up this job's partial MP4 even when the helper
        // could not execute its own cancellation cleanup.
        removeOwnedPartialOutput();
        setState(State::Cancelled);
    } else {
        removeOwnedPartialOutput();
        QString detail = QStringLiteral("Renderer exit code: %1 (0x%2)")
                             .arg(exitCode)
                             .arg(QString::number(static_cast<quint32>(exitCode), 16)
                                      .rightJustified(8, QLatin1Char('0')));
        detail += QStringLiteral("\nFrames: %1/%2; elapsed: %3 ms; encoder: %4; "
                                 "valid start: %5; completion event: %6.")
                      .arg(m_framesDone)
                      .arg(m_totalFrames)
                      .arg(elapsedMilliseconds())
                      .arg(m_encoder.isEmpty() ? QStringLiteral("unknown") : m_encoder)
                      .arg(encodingStarted() ? QStringLiteral("yes") : QStringLiteral("no"))
                      .arg(m_sawFinished ? QStringLiteral("yes") : QStringLiteral("no"));
        if (!m_errorDetail.isEmpty()) {
            detail += QLatin1Char('\n') + m_errorDetail;
        }
        const QString stderrText = QString::fromUtf8(m_stderrTail).trimmed();
        if (!stderrText.isEmpty()) {
            detail += QStringLiteral("\nRenderer stderr (last 16 KiB):\n") + stderrText;
        }
        qCWarning(lcRender).noquote() << "Render helper failed:" << detail;
        fail(status == QProcess::CrashExit
                 ? QStringLiteral(
                       "The renderer stopped unexpectedly. Your project is safe; please try again.")
             : m_errorMessage.isEmpty()
                 ? QStringLiteral("Rendering failed (exit code %1).").arg(exitCode)
                 : m_errorMessage,
             detail);
    }
    qCInfo(lcRender) << "Render job finished with state" << int(m_state);
}

void RenderJob::onProcessError(QProcess::ProcessError error)
{
    if (error == QProcess::FailedToStart) {
        removeOwnedPartialOutput();
        fail(QStringLiteral("The render helper could not be started."),
             m_helperProgram + QStringLiteral(": ") + m_process->errorString());
    }
}

} // namespace ft::rendering
