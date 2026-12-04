// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/relink_review.h"

#include <QJsonObject>
#include <QObject>
#include <QQmlEngine>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <memory>
#include <optional>

namespace ft::ui {

class MediaController;
class ProjectController;

/// Explicit, read-only relink planning followed by individually confirmed,
/// undoable media replacement. A worker never holds a controller or live Project.
class RelinkReviewController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool hasReview READ hasReview NOTIFY reviewChanged)
    Q_PROPERTY(QString folder READ folder NOTIFY reviewChanged)
    Q_PROPERTY(QVariantMap summary READ summary NOTIFY reviewChanged)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY reviewChanged)
    Q_PROPERTY(QString error READ error NOTIFY reviewChanged)
    Q_PROPERTY(int appliedCount READ appliedCount NOTIFY reviewChanged)
    Q_PROPERTY(int remainingCount READ remainingCount NOTIFY reviewChanged)
    Q_PROPERTY(QString status READ status NOTIFY reviewChanged)

public:
    RelinkReviewController(ProjectController* project, MediaController* media,
                           QObject* parent = nullptr);
    ~RelinkReviewController() override;

    [[nodiscard]] bool busy() const { return m_busy; }
    [[nodiscard]] bool hasReview() const { return m_report.has_value(); }
    [[nodiscard]] QString folder() const { return m_folder; }
    [[nodiscard]] QVariantMap summary() const { return m_summary; }
    [[nodiscard]] QVariantList entries() const { return m_entries; }
    [[nodiscard]] QString error() const { return m_error; }
    [[nodiscard]] int appliedCount() const { return m_applied.size(); }
    [[nodiscard]] int remainingCount() const;
    [[nodiscard]] QString status() const { return m_status; }

    /// Start a single bounded worker scan using an immutable project snapshot.
    /// Returns acceptance; not a claim that a matching file exists.
    Q_INVOKABLE bool scanFolder(const QString& pathOrUrl);
    /// Ask the worker to stop at its next cancellation checkpoint.
    Q_INVOKABLE void cancel();
    /// Remove a stale plan; never changes project, media or undo history.
    Q_INVOKABLE void clear();
    /// Validate and apply one chosen candidate through the existing undo API.
    Q_INVOKABLE bool relinkCandidate(const QString& assetId, const QString& pathOrUrl);
    /// Safe convenience operation: only exactly-one compatible candidates.
    /// Every change is independently validated and individually undoable.
    Q_INVOKABLE int applyUniqueCandidates();
    /// Recheck a proposed mapping without modifying project or source files.
    Q_INVOKABLE QVariantMap inspectCandidate(const QString& assetId,
                                             const QString& pathOrUrl) const;
    /// Copy a text summary with no original path disclosures.
    Q_INVOKABLE bool copySummary();
    /// Save the read-only plan, without overwriting existing files.
    Q_INVOKABLE bool exportJson(const QString& pathOrUrl, bool includePaths);
    /// Save an RFC4180 spreadsheet-safe summary for offline verification.
    Q_INVOKABLE bool exportCsv(const QString& pathOrUrl, bool includePaths);

signals:
    void busyChanged();
    void reviewChanged();
    void statusMessage(const QString& message);
    void errorOccurred(const QString& title, const QString& message);

private:
    void setBusy(bool value);
    void invalidate();
    void publishResult(media::relink_review::Report result);
    void rebuildView();
    void setFailure(const QString& message);
    [[nodiscard]] const media::relink_review::Report* currentProjectReport() const;
    [[nodiscard]] QString approvedExportPath(const QString& pathOrUrl) const;
    [[nodiscard]] bool writeNewFile(const QString& path, const QByteArray& bytes);

    ProjectController* m_project = nullptr;
    MediaController* m_media = nullptr;
    std::optional<media::relink_review::Report> m_report;
    QVariantMap m_summary;
    QVariantList m_entries;
    QSet<Id> m_applied;
    QString m_folder;
    QString m_status;
    QString m_error;
    bool m_busy = false;
    quint64 m_generation = 0;
    std::shared_ptr<std::atomic_bool> m_cancel;
};

} // namespace ft::ui
