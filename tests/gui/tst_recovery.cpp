// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors

#include "project/project_serializer.h"
#include "ui/project_controller.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace ft;

class RecoveryTest : public QObject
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
        QCoreApplication::setApplicationName(QStringLiteral("tst_recovery"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dir.path());
    }

    void renamedBackupSurvivesFailedCanonicalSave()
    {
        const Project lostEdit = Project::createNew(QStringLiteral("Renamed backup"), {});
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QDir dir(autosaveDir);
        const QString canonical = dir.filePath(lostEdit.id() + QStringLiteral(".ftproj"));
        const QString renamed = dir.filePath(lostEdit.id() + QStringLiteral("-renamed.ftproj"));
        QVERIFY(project_format::saveToFile(lostEdit, renamed));

        // A directory at the canonical destination exists, but a QSaveFile
        // cannot publish a replacement project over it.
        QVERIFY(QDir().mkpath(canonical));
        ui::ProjectController controller;
        QCOMPARE(controller.recovery().value(QStringLiteral("autosavePath")).toString(), renamed);
        QVERIFY(controller.recoverAutosave());
        QVERIFY(controller.isModified());
        QVERIFY(QFileInfo(renamed).isFile());
        const auto preserved = project_format::loadFromFile(renamed);
        QVERIFY(preserved);
        QCOMPARE(preserved->id(), lostEdit.id());

        QVERIFY(QDir().rmdir(canonical));
        const QString saved = m_dir.filePath(QStringLiteral("renamed-recovered.ftproj"));
        QVERIFY(controller.saveAs(saved));
        QVERIFY(QFile::remove(renamed));
    }

    void renamedBackupSurvivesFailedMetadataCommit()
    {
        const Project lostEdit = Project::createNew(QStringLiteral("Recovery metadata"), {});
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QDir dir(autosaveDir);
        const QString canonical = dir.filePath(lostEdit.id() + QStringLiteral(".ftproj"));
        const QString renamed = dir.filePath(lostEdit.id() + QStringLiteral("-renamed.ftproj"));
        const QString original = m_dir.filePath(QStringLiteral("metadata-original.ftproj"));
        QVERIFY(project_format::saveToFile(lostEdit, renamed));
        QFile meta(renamed + QStringLiteral(".json"));
        QVERIFY(meta.open(QIODevice::WriteOnly));
        QVERIFY(meta.write(QJsonDocument(QJsonObject{{QStringLiteral("originalPath"), original}})
                               .toJson()) > 0);
        meta.close();
        const QString blocked = canonical + QStringLiteral(".json");
        QVERIFY(QDir().mkpath(blocked));

        ui::ProjectController controller;
        QCOMPARE(controller.recovery().value(QStringLiteral("autosavePath")).toString(), renamed);
        QVERIFY(controller.recoverAutosave());
        QVERIFY(controller.isModified());
        QVERIFY(QFileInfo(canonical).isFile());
        QVERIFY(QFileInfo(renamed).isFile());
        QVERIFY(QFileInfo(renamed + QStringLiteral(".json")).isFile());
        QVERIFY(project_format::loadFromFile(renamed));

        QVERIFY(QDir().rmdir(blocked));
        QVERIFY(controller.saveAs(original));
        // No complete publication receipt exists for the canonical body.
        QVERIFY(project_format::loadFromFile(canonical));
        QVERIFY(QFile::remove(canonical));
        QVERIFY(QFile::remove(renamed));
        QVERIFY(QFile::remove(renamed + QStringLiteral(".json")));
    }

    void recoveringRenamedSnapshotPreservesDistinctCanonicalSnapshot_data()
    {
        QTest::addColumn<bool>("hasBody");
        QTest::newRow("body-and-metadata") << true;
        QTest::newRow("metadata-only") << false;
    }


    void recoveringRenamedSnapshotPreservesDistinctCanonicalSnapshot()
    {
        QFETCH(bool, hasBody);
        const Project older = Project::createNew(QStringLiteral("Earlier crash snapshot"), {});
        Project latest = older;
        latest.setName(QStringLiteral("Selected crash snapshot"));
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QDir directory(autosaveDir);
        const QString canonical = directory.filePath(older.id() + QStringLiteral(".ftproj"));
        const QString renamed = directory.filePath(older.id() + QStringLiteral("-renamed.ftproj"));
        const QString metadata = canonical + QStringLiteral(".json");
        const QByteArray metadataBytes = R"({"name":"Earlier backup metadata"})";
        if (hasBody) {
            QVERIFY(project_format::saveToFile(older, canonical));
        }
        QVERIFY(project_format::saveToFile(latest, renamed));
        const auto bytesAt = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const QByteArray earlierBytes = bytesAt(canonical);
        const QByteArray selectedBytes = bytesAt(renamed);
        QCOMPARE(earlierBytes.isEmpty(), !hasBody);
        QVERIFY(!selectedBytes.isEmpty());
        if (hasBody) {
            QFile file(canonical);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-120),
                                     QFileDevice::FileModificationTime));
        }
        {
            QFile file(metadata);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(metadataBytes), metadataBytes.size());
        }

        ui::ProjectController controller;
        QCOMPARE(controller.recovery().value(QStringLiteral("autosavePath")).toString(), renamed);
        QVERIFY(controller.recoverAutosave());
        QCOMPARE(controller.name(), latest.name());
        QCOMPARE(bytesAt(canonical), earlierBytes);
        QCOMPARE(bytesAt(metadata), metadataBytes);
        QCOMPARE(bytesAt(renamed), selectedBytes);

        const QStringList generated =
            directory.entryList({older.id() + QStringLiteral("-recovered-*.ftproj")}, QDir::Files);
        QCOMPARE(generated.size(), 1);
        const QString privateCopy = directory.filePath(generated.first());
        QVERIFY(controller.renameProject(QStringLiteral("Subsequent recovery edit")));
        controller.autosave();
        const auto updated = project_format::loadFromFile(privateCopy);
        QVERIFY(updated);
        QCOMPARE(updated->name(), QStringLiteral("Subsequent recovery edit"));
        QVERIFY(controller.saveAs(m_dir.filePath(QStringLiteral("rescued-edit.ftproj"))));
        QVERIFY(!QFileInfo::exists(privateCopy));
        QVERIFY(!QFileInfo::exists(privateCopy + QStringLiteral(".json")));
        QCOMPARE(bytesAt(canonical), earlierBytes);
        QCOMPARE(bytesAt(metadata), metadataBytes);
        QCOMPARE(bytesAt(renamed), selectedBytes);
        QCOMPARE(QFileInfo::exists(canonical), hasBody);
        if (hasBody) {
            QVERIFY(QFile::remove(canonical));
        }
        QVERIFY(QFile::remove(metadata));
        QVERIFY(QFile::remove(renamed));
    }

    void renamedBackupKeepsOriginalPathAfterSuccessfulRecovery()
    {
        const Project lostEdit = Project::createNew(QStringLiteral("Recover location"), {});
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QDir dir(autosaveDir);
        const QString canonical = dir.filePath(lostEdit.id() + QStringLiteral(".ftproj"));
        const QString renamed = dir.filePath(lostEdit.id() + QStringLiteral("-renamed.ftproj"));
        const QString original = m_dir.filePath(QStringLiteral("original.ftproj"));
        QVERIFY(project_format::saveToFile(lostEdit, renamed));
        QFile meta(renamed + QStringLiteral(".json"));
        QVERIFY(meta.open(QIODevice::WriteOnly));
        QVERIFY(meta.write(QJsonDocument(QJsonObject{{QStringLiteral("originalPath"), original}})
                               .toJson()) > 0);
        meta.close();

        ui::ProjectController controller;
        QCOMPARE(controller.recovery().value(QStringLiteral("originalPath")).toString(), original);
        QVERIFY(controller.recoverAutosave());
        QVERIFY(!QFileInfo::exists(renamed));
        QVERIFY(!QFileInfo::exists(renamed + QStringLiteral(".json")));
        QVERIFY(QFileInfo(canonical).isFile());

        controller.autosave(); // Simulate the next periodic save.
        QFile refreshed(canonical + QStringLiteral(".json"));
        QVERIFY(refreshed.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(refreshed.readAll())
                     .object()
                     .value(QStringLiteral("originalPath"))
                     .toString(),
                 original);
        refreshed.close();
        QVERIFY(controller.saveAs(original));
        QVERIFY(!QFileInfo::exists(canonical));
    }

    void unreadableNewestBackupDoesNotHideOlderBackup()
    {
        const Project lostEdit = Project::createNew(QStringLiteral("Older recoverable edit"), {});
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QDir dir(autosaveDir);
        const QString first = dir.filePath(lostEdit.id() + QStringLiteral("-older.ftproj"));
        const QString corrupt = dir.filePath(lostEdit.id() + QStringLiteral(".ftproj"));
        const QByteArray incomplete = R"({"version":8,"project":)";
        QVERIFY(project_format::saveToFile(lostEdit, first));
        {
            QFile file(first);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-120),
                                     QFileDevice::FileModificationTime));
        }
        {
            QFile file(corrupt);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(incomplete), incomplete.size());
        }
        {
            QFile file(corrupt);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-60),
                                     QFileDevice::FileModificationTime));
        }
        const QString metadata = corrupt + QStringLiteral(".json");
        const QByteArray metadataBytes = R"({"name":"Interrupted project"})";
        {
            QFile file(metadata);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(metadataBytes), metadataBytes.size());
        }
        const auto bytesAt = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const QByteArray olderBytes = bytesAt(first);
        QVERIFY(!olderBytes.isEmpty());
        QString alternate;
        {
            ui::ProjectController firstLaunch;
            const Id originalId = firstLaunch.project().id();
            QSignalSpy errors(&firstLaunch, &ui::ProjectController::errorOccurred);
            QCOMPARE(firstLaunch.recovery().value(QStringLiteral("autosavePath")).toString(),
                     corrupt);
            QVERIFY(!firstLaunch.recoverAutosave());
            QCOMPARE(errors.size(), 1);
            QCOMPARE(firstLaunch.project().id(), originalId);
            QVERIFY(!firstLaunch.isModified());
            QCOMPARE(firstLaunch.recovery().value(QStringLiteral("autosavePath")).toString(),
                     first);
            QCOMPARE(bytesAt(corrupt), incomplete);
            QCOMPARE(bytesAt(metadata), metadataBytes);
            QVERIFY(firstLaunch.recoverAutosave());
            QCOMPARE(firstLaunch.project().id(), lostEdit.id());
            QVERIFY(firstLaunch.isModified());
            const QStringList generated =
                dir.entryList({lostEdit.id() + QStringLiteral("-recovered-*.ftproj")}, QDir::Files);
            QCOMPARE(generated.size(), 1);
            alternate = dir.filePath(generated.first());
            QVERIFY(firstLaunch.renameProject(QStringLiteral("Further recovered edit")));
            firstLaunch.autosave();
            const auto rewritten = project_format::loadFromFile(alternate);
            QVERIFY(rewritten);
            QCOMPARE(rewritten->name(), QStringLiteral("Further recovered edit"));
            QCOMPARE(bytesAt(corrupt), incomplete);
            QCOMPARE(bytesAt(metadata), metadataBytes);
        }
        {
            // The alternate is newest now. No skipped-path state survived the
            // first controller, and this recovery must still preserve evidence.
            ui::ProjectController secondLaunch;
            QCOMPARE(secondLaunch.recovery().value(QStringLiteral("autosavePath")).toString(),
                     alternate);
            QVERIFY(secondLaunch.recoverAutosave());
            QCOMPARE(secondLaunch.name(), QStringLiteral("Further recovered edit"));
            QVERIFY(secondLaunch.createCheckpoint(QStringLiteral("Recovered cut")));
            const QVariantList entries =
                secondLaunch.checkpointHistory().value(QStringLiteral("entries")).toList();
            QCOMPARE(entries.size(), 1);
            const Id checkpoint = entries.first().toMap().value(QStringLiteral("id")).toString();
            QVERIFY(!checkpoint.isEmpty());
            QVERIFY(secondLaunch.renameProject(QStringLiteral("Temporary checkpoint test edit")));
            secondLaunch.autosave();
            QVERIFY(secondLaunch.restoreCheckpoint(lostEdit.id(), checkpoint));
            QCOMPARE(secondLaunch.name(), QStringLiteral("Further recovered edit"));
            QVERIFY(secondLaunch.isModified());
            QCOMPARE(bytesAt(corrupt), incomplete);
            QCOMPARE(bytesAt(metadata), metadataBytes);
            QCOMPARE(bytesAt(first), olderBytes);
            const auto checkpointAutosave = project_format::loadFromFile(alternate);
            QVERIFY(checkpointAutosave);
            QCOMPARE(checkpointAutosave->name(), QStringLiteral("Further recovered edit"));
            QVERIFY(secondLaunch.removeCheckpoint(lostEdit.id(), checkpoint));
            secondLaunch.autosave();
            const QString userSave = m_dir.filePath(QStringLiteral("after-fallback.ftproj"));
            QVERIFY(secondLaunch.saveAs(userSave));
            QVERIFY(secondLaunch.renameProject(QStringLiteral("Discarded after recovery")));
            secondLaunch.autosave();
            QVERIFY(QFileInfo::exists(alternate));
            secondLaunch.undo();
            QVERIFY(!secondLaunch.isModified());
            QVERIFY(!QFileInfo::exists(alternate));
            const auto saved = project_format::loadFromFile(userSave);
            QVERIFY(saved);
            QCOMPARE(saved->name(), QStringLiteral("Further recovered edit"));
        }
        QVERIFY(!QFileInfo::exists(alternate));
        QVERIFY(!QFileInfo::exists(alternate + QStringLiteral(".json")));
        QCOMPARE(bytesAt(corrupt), incomplete);
        QCOMPARE(bytesAt(metadata), metadataBytes);
        QCOMPARE(bytesAt(first), olderBytes);
        QVERIFY(QFile::remove(first));
        QVERIFY(QFile::remove(corrupt));
        QVERIFY(QFile::remove(metadata));
    }

    void failedBackupRemainsListedOnNextLaunch()
    {
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QString backup = QDir(autosaveDir).filePath(createId() + QStringLiteral(".ftproj"));
        {
            QFile file(backup);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("garbled") > 0);
        }
        {
            ui::ProjectController previousLaunch;
            QCOMPARE(previousLaunch.recovery().value(QStringLiteral("autosavePath")).toString(),
                     backup);
            QVERIFY(!previousLaunch.recoverAutosave());
            QVERIFY(previousLaunch.recovery().isEmpty());
            QVERIFY(!previousLaunch.isModified());
        }
        {
            ui::ProjectController nextLaunch;
            QCOMPARE(nextLaunch.recovery().value(QStringLiteral("autosavePath")).toString(),
                     backup);
            QVERIFY(!nextLaunch.recoverAutosave());
            QVERIFY(nextLaunch.recovery().isEmpty());
        }
        QVERIFY(QFile::remove(backup));
    }

    void returningToSavedEditRetiresOnlyTheCurrentSnapshots()
    {
        const QString savedPath = m_dir.filePath(QStringLiteral("undo-clean.ftproj"));
        ui::ProjectController controller;
        QVERIFY(controller.renameProject(QStringLiteral("Saved state")));
        QVERIFY(controller.saveAs(savedPath));
        const QString backup = QDir(ui::ProjectController::autosaveDirectory())
                                   .filePath(controller.project().id() + QStringLiteral(".ftproj"));
        const QString meta = backup + QStringLiteral(".json");
        const auto cleanup = qScopeGuard([&] {
            QFile::remove(backup);
            QFile::remove(meta);
        });
        const auto contents = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const QByteArray savedBytes = contents(savedPath);
        QVERIFY(!savedBytes.isEmpty());

        QVERIFY(controller.renameProject(QStringLiteral("Draft edit")));
        for (int attempt = 0; attempt < 2; ++attempt) {
            QVERIFY(controller.isModified());
            controller.autosave();
            QVERIFY(QFileInfo::exists(backup));
            QVERIFY(QFileInfo::exists(meta));
            const auto draft = project_format::loadFromFile(backup);
            QVERIFY(draft);
            QCOMPARE(draft->name(), QStringLiteral("Draft edit"));
            controller.undo();
            QVERIFY(!controller.isModified());
            QCOMPARE(controller.name(), QStringLiteral("Saved state"));
            QVERIFY(!QFileInfo::exists(backup));
            QVERIFY(!QFileInfo::exists(meta));
            QCOMPARE(contents(savedPath), savedBytes);

            // A second controller has no in-memory knowledge of the first
            // instance and therefore observes the disk state after a crash.
            ui::ProjectController restarted;
            QVERIFY(restarted.recovery().isEmpty());
            QVERIFY(restarted.openProject(savedPath));
            QCOMPARE(restarted.name(), QStringLiteral("Saved state"));
            controller.redo();
        }

        QVERIFY(controller.save());
        const QByteArray resaved = contents(savedPath);
        QVERIFY(!resaved.isEmpty());
        QVERIFY(resaved != savedBytes);
        // Redo can also revisit the clean index after the user undoes a save.
        controller.undo();
        QVERIFY(controller.isModified());
        controller.autosave();
        QVERIFY(QFileInfo::exists(backup));
        controller.redo();
        QVERIFY(!controller.isModified());
        QVERIFY(!QFileInfo::exists(backup));
        QVERIFY(!QFileInfo::exists(meta));
        QCOMPARE(contents(savedPath), resaved);
    }

    void returningToCleanDoesNotDeleteAReplacedBackup_data()
    {
        QTest::addColumn<bool>("replaceBody");
        QTest::newRow("foreign-project-with-our-sidecar") << true;
        QTest::newRow("our-project-with-foreign-sidecar") << false;
    }

    void returningToCleanDoesNotDeleteAReplacedBackup()
    {
        QFETCH(bool, replaceBody);
        ui::ProjectController controller;
        const QString savedPath =
            m_dir.filePath(QStringLiteral("undo-foreign-%1.ftproj").arg(replaceBody));
        QVERIFY(controller.saveAs(savedPath));
        const QDir dir(ui::ProjectController::autosaveDirectory());
        QVERIFY(QDir().mkpath(dir.path()));
        const QString backup = dir.filePath(controller.project().id() + QStringLiteral(".ftproj"));
        const QString meta = backup + QStringLiteral(".json");
        const auto cleanup = qScopeGuard([&] {
            QFile::remove(backup);
            QFile::remove(meta);
        });
        const auto contents = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const auto overwrite = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        QVERIFY(overwrite(backup, QByteArray("preexisting snapshot")));
        QVERIFY(overwrite(meta, QByteArray("{}")));
        QVERIFY(controller.renameProject(QStringLiteral("Unsaved edit")));
        controller.undo();
        QCOMPARE(contents(backup), QByteArray("preexisting snapshot"));
        QCOMPARE(contents(meta), QByteArray("{}"));

        controller.redo();
        controller.autosave();
        QCOMPARE(contents(backup), QByteArray("preexisting snapshot"));
        QCOMPARE(contents(meta), QByteArray("{}"));
        QVERIFY(QFile::remove(backup));
        QVERIFY(QFile::remove(meta));
        controller.autosave();
        const QByteArray written = contents(backup);
        const QByteArray writtenMetadata = contents(meta);
        QVERIFY(!written.isEmpty());
        QVERIFY(!writtenMetadata.isEmpty());
        QByteArray replacement = written;
        if (replaceBody) {
            // Keep exactly the same byte count so a size-only check cannot pass.
            replacement[0] = '!';
            QVERIFY(overwrite(backup, replacement));
        } else {
            QVERIFY(overwrite(meta, QByteArray(R"({"name":"A different writer"})")));
        }
        const QByteArray desiredMeta = contents(meta);
        controller.autosave(); // A formerly owned path is no longer proof.
        QCOMPARE(contents(backup), replacement);
        QCOMPARE(contents(meta), desiredMeta);
        controller.undo();
        QVERIFY(!controller.isModified());
        QCOMPARE(contents(backup), replacement);
        QCOMPARE(contents(meta), desiredMeta);
    }

    void timerNeverClobbersUnownedBackupParts_data()
    {
        QTest::addColumn<bool>("bodyExists");
        QTest::addColumn<bool>("metadataExists");
        QTest::newRow("legacy-body") << true << false;
        QTest::newRow("orphan-metadata") << false << true;
        QTest::newRow("prior-complete-backup") << true << true;
    }

    void timerNeverClobbersUnownedBackupParts()
    {
        QFETCH(bool, bodyExists);
        QFETCH(bool, metadataExists);
        const Project saved = Project::createNew(QStringLiteral("Saved edit"), {});
        Project draft = saved;
        draft.setName(QStringLiteral("Previous unsaved edit"));
        const QString original = m_dir.filePath(saved.id() + QStringLiteral(".ftproj"));
        QVERIFY(project_format::saveToFile(saved, original));
        const QDir dir(ui::ProjectController::autosaveDirectory());
        QVERIFY(QDir().mkpath(dir.path()));
        const QString backup = dir.filePath(saved.id() + QStringLiteral(".ftproj"));
        const QString metadata = backup + QStringLiteral(".json");
        const auto cleanup = qScopeGuard([&] {
            QFile::remove(backup);
            QFile::remove(metadata);
        });
        if (bodyExists) {
            QVERIFY(project_format::saveToFile(draft, backup));
        }
        const QByteArray metadataBytes = R"({"name":"Previous unsaved edit","writeId":"older"})";
        if (metadataExists) {
            QFile file(metadata);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(metadataBytes), metadataBytes.size());
        }
        const auto contents = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const QByteArray backupBytes = contents(backup);

        ui::ProjectController current;
        QVERIFY(current.openProject(original));
        QVERIFY(current.renameProject(QStringLiteral("First current edit")));
        QSignalSpy status(&current, &ui::ProjectController::statusMessage);
        current.autosave();
        current.autosave();
        QCOMPARE(status.size(), 1);
        QVERIFY(status.constFirst().constFirst().toString().contains(
            QStringLiteral("Autosave paused")));
        QVERIFY(current.isModified());
        QCOMPARE(QFileInfo::exists(backup), bodyExists);
        QCOMPARE(QFileInfo::exists(metadata), metadataExists);
        QCOMPARE(contents(backup), backupBytes);
        QCOMPARE(contents(metadata), metadataExists ? metadataBytes : QByteArray{});

        if (bodyExists) {
            QVERIFY(QFile::remove(backup));
        }
        if (metadataExists) {
            QVERIFY(QFile::remove(metadata));
        }
        current.autosave();
        const auto first = project_format::loadFromFile(backup);
        QVERIFY(first);
        QCOMPARE(first->name(), QStringLiteral("First current edit"));
        QVERIFY(current.renameProject(QStringLiteral("Second current edit")));
        current.autosave();
        const auto second = project_format::loadFromFile(backup);
        QVERIFY(second);
        QCOMPARE(second->name(), QStringLiteral("Second current edit"));
        QVERIFY(current.save());
        QVERIFY(!QFileInfo::exists(backup));
        QVERIFY(!QFileInfo::exists(metadata));
    }

    void openingAndSavingDoNotRetireAnUnownedBackup_data()
    {
        QTest::addColumn<bool>("saveAs");
        QTest::newRow("save-as") << true;
        QTest::newRow("replace-with-new") << false;
    }

    void openingAndSavingDoNotRetireAnUnownedBackup()
    {
        QFETCH(bool, saveAs);
        const QString stem =
            saveAs ? QStringLiteral("ownership-save") : QStringLiteral("ownership-replace");
        const QString original = m_dir.filePath(stem + QStringLiteral(".ftproj"));
        const Project saved = Project::createNew(QStringLiteral("Saved edit"), {});
        QVERIFY(project_format::saveToFile(saved, original));
        QVERIFY(QDir().mkpath(ui::ProjectController::autosaveDirectory()));
        const QString backup = QDir(ui::ProjectController::autosaveDirectory())
                                   .filePath(saved.id() + QStringLiteral(".ftproj"));
        const QString meta = backup + QStringLiteral(".json");
        {
            // Create a real newer project snapshot through a different controller.
            ui::ProjectController previous;
            QVERIFY(previous.openProject(original));
            QVERIFY(previous.renameProject(QStringLiteral("Previous unsaved edit")));
            previous.autosave();
        }
        const auto contents = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const QByteArray backupBytes = contents(backup);
        const QByteArray metadata = contents(meta);
        QVERIFY(!backupBytes.isEmpty());
        QVERIFY(!metadata.isEmpty());

        ui::ProjectController current;
        QCOMPARE(current.recovery().value(QStringLiteral("autosavePath")).toString(), backup);
        QVERIFY(current.openProject(original));
        QVERIFY(!current.isModified());
        QCOMPARE(current.name(), QStringLiteral("Saved edit"));
        if (saveAs) {
            QVERIFY(current.saveAs(m_dir.filePath(stem + QStringLiteral("-copy.ftproj"))));
        } else {
            QVERIFY(current.newProject(0, QStringLiteral("New edit")));
        }
        QCOMPARE(contents(backup), backupBytes);
        QCOMPARE(contents(meta), metadata);

        // An explicit discard after a fresh scan still removes that exact backup.
        ui::ProjectController reviewer;
        QCOMPARE(reviewer.recovery().value(QStringLiteral("autosavePath")).toString(), backup);
        reviewer.discardAutosave();
        QVERIFY(!QFileInfo::exists(backup));
        QVERIFY(!QFileInfo::exists(meta));
        QVERIFY(project_format::loadFromFile(original));
    }

    void recoveringDoesNotDeleteTheOnlyBackup()
    {
        const Project lostEdit = Project::createNew(QStringLiteral("Recovered edit"), {});
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QString backup =
            QDir(autosaveDir).filePath(lostEdit.id() + QStringLiteral(".ftproj"));
        const Status written = project_format::saveToFile(lostEdit, backup);
        QVERIFY2(written, qPrintable(written ? QString() : written.error().toString()));

        {
            ui::ProjectController firstLaunch;
            QCOMPARE(firstLaunch.recovery().value(QStringLiteral("autosavePath")).toString(),
                     backup);
            QVERIFY(firstLaunch.recoverAutosave());
            QCOMPARE(firstLaunch.project().id(), lostEdit.id());
            // A second unexpected shutdown can happen before the user chooses Save As.
            QVERIFY2(QFileInfo::exists(backup), "Recover deleted the only remaining autosave");
            const Result<Project> restored = project_format::loadFromFile(backup);
            QVERIFY2(restored, qPrintable(restored ? QString() : restored.error().toString()));
            QCOMPARE(restored->id(), lostEdit.id());
            QVERIFY(firstLaunch.project().id() == restored->id());
        }

        {
            ui::ProjectController secondLaunch;
            QCOMPARE(secondLaunch.recovery().value(QStringLiteral("autosavePath")).toString(),
                     backup);
            QVERIFY(secondLaunch.recoverAutosave());
            const QString saved = m_dir.filePath(QStringLiteral("saved-after-recovery.ftproj"));
            QVERIFY(secondLaunch.saveAs(saved));
            QVERIFY(QFileInfo::exists(saved));
            QVERIFY(!QFileInfo::exists(backup));
            QVERIFY(!QFileInfo::exists(backup + QStringLiteral(".json")));
        }
    }
};

QTEST_MAIN(RecoveryTest)
#include "tst_recovery.moc"
