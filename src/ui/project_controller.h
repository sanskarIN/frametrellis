// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#pragma once

#include "core/ids.h"
#include "editing/project_document.h"

#include <QByteArray>
#include <QObject>
#include <QQmlEngine>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

namespace ft::ui {

/// Owns the open ProjectDocument and exposes its lifecycle to QML: new/open/save, undo/redo,
/// recent projects, and periodic autosaves that are offered for recovery after a crash.
class ProjectController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")

    Q_PROPERTY(QString title READ title NOTIFY documentStateChanged)
    Q_PROPERTY(QString name READ name NOTIFY documentStateChanged)
    Q_PROPERTY(QString filePath READ filePath NOTIFY documentStateChanged)
    Q_PROPERTY(bool hasFilePath READ hasFilePath NOTIFY documentStateChanged)
    Q_PROPERTY(bool modified READ isModified NOTIFY documentStateChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    Q_PROPERTY(QString undoText READ undoText NOTIFY historyChanged)
    Q_PROPERTY(QString redoText READ redoText NOTIFY historyChanged)
    Q_PROPERTY(QString settingsSummary READ settingsSummary NOTIFY settingsChanged)
    Q_PROPERTY(int frameWidth READ frameWidth NOTIFY settingsChanged)
    Q_PROPERTY(int frameHeight READ frameHeight NOTIFY settingsChanged)
    Q_PROPERTY(double frameRate READ frameRate NOTIFY settingsChanged)
    Q_PROPERTY(QStringList recentProjects READ recentProjects NOTIFY recentProjectsChanged)
    Q_PROPERTY(QVariantList presets READ presets CONSTANT)
    Q_PROPERTY(QVariantMap recovery READ recovery NOTIFY recoveryChanged)

public:
    explicit ProjectController(QObject* parent = nullptr);
    ~ProjectController() override;

    [[nodiscard]] ProjectDocument* document() const { return m_document.get(); }
    [[nodiscard]] const Project& project() const { return m_document->project(); }
    /// Runs an edit, reporting failures to the user. Returns true when it succeeded.
    bool execute(std::unique_ptr<EditCommand> command);

    [[nodiscard]] QString title() const;
    [[nodiscard]] QString name() const { return m_document->project().name(); }
    [[nodiscard]] QString filePath() const { return m_document->filePath(); }
    [[nodiscard]] bool hasFilePath() const { return m_document->hasFilePath(); }
    [[nodiscard]] bool isModified() const { return m_document->isModified(); }
    [[nodiscard]] bool canUndo() const { return m_document->canUndo(); }
    [[nodiscard]] bool canRedo() const { return m_document->canRedo(); }
    [[nodiscard]] QString undoText() const { return m_document->undoText(); }
    [[nodiscard]] QString redoText() const { return m_document->redoText(); }
    [[nodiscard]] QString settingsSummary() const;
    [[nodiscard]] int frameWidth() const { return project().settings().width; }
    [[nodiscard]] int frameHeight() const { return project().settings().height; }
    [[nodiscard]] double frameRate() const { return project().settings().frameRate.toDouble(); }
    [[nodiscard]] QStringList recentProjects() const { return m_recent; }
    [[nodiscard]] QVariantList presets() const;
    [[nodiscard]] QVariantMap recovery() const { return m_recovery; }

    Q_INVOKABLE bool newProject(int presetIndex, const QString& name);
    Q_INVOKABLE bool openProject(const QString& pathOrUrl);
    Q_INVOKABLE bool save();
    Q_INVOKABLE bool saveAs(const QString& pathOrUrl);
    /// Rename project metadata (not its disk filename) as an undoable edit.
    Q_INVOKABLE bool renameProject(const QString& newName);
    /// Manual immutable snapshots for the current project's stable ID.
    Q_INVOKABLE QVariantMap checkpointHistory() const;
    Q_INVOKABLE bool createCheckpoint(const QString& label);
    Q_INVOKABLE QVariantMap compareCheckpoint(const QString& projectId,
                                              const QString& checkpointId) const;
    /// Opens a checkpoint as unsaved work. The caller guards current unsaved edits.
    Q_INVOKABLE bool restoreCheckpoint(const QString& projectId, const QString& checkpointId);
    Q_INVOKABLE bool removeCheckpoint(const QString& projectId, const QString& checkpointId);
    /// Atomically write a read-only CSV report of timeline clips; does not alter undo or save
    /// state.
    Q_INVOKABLE bool exportClipListCsv(const QString& pathOrUrl);
    /// Read-only structural timeline review, limited to 200 rows for the dialog.
    Q_INVOKABLE QVariantMap timelineReview() const;
    /// Export the same review as JSON or self-contained HTML.
    Q_INVOKABLE bool exportTimelineReview(const QString& pathOrUrl);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void clearRecentProjects();
    Q_INVOKABLE QString suggestedFileName() const;
    Q_INVOKABLE QString projectFolder() const;
    /// Opens the autosave described by recovery() as an unsaved document.
    Q_INVOKABLE bool recoverAutosave();
    Q_INVOKABLE void discardAutosave();
    /// Writes an autosave now if there are unsaved changes (also run by a timer).
    Q_INVOKABLE void autosave();
    /// Retires only the autosave this controller fully published (on clean exit).
    void removeOwnAutosave();

    static QString localPath(const QString& pathOrUrl);
    static QString autosaveDirectory();
    static QString checkpointDirectory();

signals:
    void documentReplaced();
    void documentStateChanged();
    void historyChanged();
    void settingsChanged();
    void projectChanged(const ft::ChangeSet& changes);
    void recentProjectsChanged();
    void recoveryChanged();
    void errorOccurred(const QString& title, const QString& message);
    void statusMessage(const QString& message);

private:
    void adopt(std::unique_ptr<ProjectDocument> document, bool preserveMatchingAutosave = false,
               const QString& activeRecoveryAutosave = {});
    [[nodiscard]] bool writeAutosave(const QString& originalPath = {});
    void addRecent(const QString& path);
    void loadRecent();
    void scanAutosaves();
    [[nodiscard]] QString canonicalAutosavePath() const;
    [[nodiscard]] QString autosavePath() const;
    void retireSessionAutosave();
    void reportError(const QString& title, const Error& error);

    std::unique_ptr<ProjectDocument> m_document;
    QStringList m_recent;
    QVariantMap m_recovery;
    // Failed candidates stay on disk and are skipped only for this launch.
    QSet<QString> m_skippedAutosaves;
    const Id m_recoverySessionId = createId();
    QString m_activeRecoveryAutosave;

    struct AutosaveReceipt
    {
        QString path;
        QByteArray projectDigest;
        QByteArray metadata;
    };
    [[nodiscard]] static bool ownsAutosave(const QString& path, const AutosaveReceipt& receipt);
    AutosaveReceipt m_autosaveReceipt;
    bool m_reportedAutosaveCollision = false;
    QTimer m_autosaveTimer;
};

} // namespace ft::ui
