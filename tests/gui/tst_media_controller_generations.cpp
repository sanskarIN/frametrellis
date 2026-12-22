// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
#include "engine/mlt_runtime.h"
#include "ui/media_controller.h"
#include "ui/project_controller.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

using namespace ft;

class MediaControllerGenerationTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_settings;
    using Controller = ui::MediaController;

    struct Fixture
    {
        ui::ProjectController project;
        Controller media{&project, std::make_shared<ui::ThumbnailRegistry>()};
    };

    static void drainWorkers()
    {
        QVERIFY(QThreadPool::globalInstance()->waitForDone(10'000));
        QCoreApplication::processEvents();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_settings.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("FrameTrellisTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_media_controller_generations"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
    }

    void replacementDuringFileImportStatusCancelsSubmission()
    {
        Fixture f;
        const Id previous = f.project.project().id();
        QSignalSpy errors(&f.media, &Controller::importProblems);
        QSignalSpy imported(&f.media, &Controller::imported);
        bool replaced = false;
        connect(&f.media, &Controller::statusMessage, this, [&](const QString& text) {
            if (!replaced && text.startsWith(QStringLiteral("Importing "))) {
                replaced = f.project.newProject(0, QStringLiteral("Replacement"));
            }
        });

        f.media.importFiles({m_settings.filePath(QStringLiteral("old.wav"))});
        QVERIFY(replaced);
        QVERIFY(f.project.project().id() != previous);
        QCOMPARE(f.media.pendingImports(), 0);
        QVERIFY(!f.media.importing());
        drainWorkers();
        QCOMPARE(errors.count(), 0);
        QCOMPARE(imported.count(), 0);
        QVERIFY(f.project.project().media().empty());
    }

    void replacementDuringFolderSubmissionCancelsScan()
    {
        Fixture f;
        QSignalSpy errors(&f.media, &Controller::importProblems);
        bool replaced = false;
        connect(&f.media, &Controller::importingChanged, this, [&] {
            if (!replaced && f.media.importing()) {
                replaced = true;
                QVERIFY(f.project.newProject(0, QStringLiteral("New document")));
            }
        });

        QVERIFY(!f.media.importFolder(m_settings.filePath(QStringLiteral("missing"))));
        QVERIFY(replaced);
        QVERIFY(!f.media.importing());
        QCOMPARE(f.media.pendingImports(), 0);
        drainWorkers();
        QCOMPARE(errors.count(), 0);
        QVERIFY(f.project.project().media().empty());
    }

    void replacementDuringFolderCompletionSuppressesOldErrors()
    {
        Fixture f;
        QSignalSpy errors(&f.media, &Controller::importProblems);
        bool sawStart = false;
        bool replaced = false;
        connect(&f.media, &Controller::importingChanged, this, [&] {
            if (f.media.importing()) {
                sawStart = true;
            } else if (sawStart && !replaced) {
                replaced = true;
                QVERIFY(f.project.newProject(0, QStringLiteral("New document")));
            }
        });

        QVERIFY(f.media.importFolder(m_settings.filePath(QStringLiteral("missing-folder"))));
        QTRY_VERIFY_WITH_TIMEOUT(replaced, 10'000);
        QVERIFY(!f.media.importing());
        drainWorkers();
        QCOMPARE(errors.count(), 0);
        QVERIFY(f.project.project().media().empty());
    }

    void oldScanCannotSubmitFilesIntoReplacementProject()
    {
        Fixture f;
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QFile candidate(folder.filePath(QStringLiteral("old.wav")));
        QVERIFY(candidate.open(QIODevice::WriteOnly));
        QVERIFY(candidate.write("test") > 0);
        candidate.close();

        QSignalSpy errors(&f.media, &Controller::importProblems);
        QSignalSpy imported(&f.media, &Controller::imported);
        bool replaced = false;
        connect(&f.media, &Controller::importingChanged, this, [&] {
            if (!f.media.importing() && !replaced) {
                replaced = true;
                QVERIFY(f.project.newProject(0, QStringLiteral("Fresh project")));
            }
        });

        QVERIFY(f.media.importFolder(folder.path()));
        QTRY_VERIFY_WITH_TIMEOUT(replaced, 10'000);
        drainWorkers();
        QCOMPARE(f.media.pendingImports(), 0);
        QVERIFY(!f.media.importing());
        QCOMPARE(errors.count(), 0);
        QCOMPARE(imported.count(), 0);
        QVERIFY(f.project.project().media().empty());
    }

    void replacementDuringRelinkCompletionSuppressesOldErrors()
    {
        Fixture f;
        MediaAsset missing;
        missing.id = createId();
        missing.filePath = m_settings.filePath(QStringLiteral("unavailable.png"));
        missing.name = QStringLiteral("Unavailable");
        missing.status = MediaStatus::Missing;
        missing.info.kind = MediaKind::Image;
        missing.info.hasVideo = true;
        missing.info.width = 32;
        missing.info.height = 18;
        QVERIFY(
            f.project.execute(std::make_unique<AddMediaCommand>(std::vector<MediaAsset>{missing})));
        QSignalSpy errors(&f.media, &Controller::importProblems);
        bool sawStart = false;
        bool replaced = false;
        connect(&f.media, &Controller::importingChanged, this, [&] {
            if (f.media.importing()) {
                sawStart = true;
            } else if (sawStart && !replaced) {
                replaced = true;
                QVERIFY(f.project.newProject(0, QStringLiteral("Unrelated document")));
            }
        });

        QVERIFY(f.media.relinkMissingFolder(m_settings.filePath(QStringLiteral("missing"))));
        QTRY_VERIFY_WITH_TIMEOUT(replaced, 10'000);
        drainWorkers();
        QCOMPARE(errors.count(), 0);
        QVERIFY(!f.media.importing());
        QVERIFY(f.project.project().media().empty());
        QVERIFY(!f.project.canUndo());
    }

    void folderRelinkRechecksProbedFileAtCommit_data()
    {
        QTest::addColumn<int>("change");
        QTest::newRow("unchanged") << 0;
        QTest::newRow("new-bytes-after-probe") << 1;
        QTest::newRow("new-timestamp-after-probe") << 2;
    }

    void folderRelinkRechecksProbedFileAtCommit()
    {
        QFETCH(int, change);
        const Status engine = engine::MltRuntime::initialize();
        QVERIFY(engine);
        QTemporaryDir originals;
        QTemporaryDir replacements;
        QVERIFY(originals.isValid());
        QVERIFY(replacements.isValid());
        const QString candidate = replacements.filePath(QStringLiteral("unit-still.png"));
        QImage initial(32, 18, QImage::Format_RGB32);
        initial.fill(Qt::red);
        QVERIFY(initial.save(candidate));
        const QFileInfo originalInfo(candidate);
        const qint64 originalBytes = originalInfo.size();
        QVERIFY(originalBytes > 0);
        const QDateTime originalTime = originalInfo.lastModified();
        QVERIFY(originalTime.isValid());

        Fixture f;
        MediaAsset missing;
        missing.id = createId();
        missing.filePath = originals.filePath(QStringLiteral("unit-still.png"));
        missing.name = QStringLiteral("Missing still");
        missing.status = MediaStatus::Missing;
        missing.info.kind = MediaKind::Image;
        missing.info.hasVideo = true;
        missing.info.width = 32;
        missing.info.height = 18;
        std::vector<MediaAsset> assets{missing};
        MediaAsset second = missing;
        QString secondCandidate;
        if (change == 0) {
            second.id = createId();
            second.name = QStringLiteral("Second missing still");
            second.filePath = originals.filePath(QStringLiteral("second-still.png"));
            secondCandidate = replacements.filePath(QStringLiteral("second-still.png"));
            QVERIFY(initial.save(secondCandidate));
            assets.push_back(second);
        }
        QVERIFY(f.project.execute(std::make_unique<AddMediaCommand>(assets)));
        QVERIFY(f.project.saveAs(originals.filePath(QStringLiteral("saved.ftproj"))));
        QVERIFY(!f.project.isModified());
        QSignalSpy status(&f.media, &Controller::statusMessage);
        QSignalSpy errors(&f.media, &Controller::importProblems);
        bool scanning = false;
        bool completionObserved = false;
        bool mutationSucceeded = true;
        connect(&f.media, &Controller::importingChanged, this, [&] {
            if (f.media.importing()) {
                scanning = true;
                return;
            }
            if (!scanning || completionObserved) {
                return;
            }
            // The worker has produced its immutable probe result, but this
            // direct signal fires before the controller applies any candidates.
            completionObserved = true;
            if (change == 1) {
                QImage updated(127, 93, QImage::Format_RGB32);
                for (int y = 0; y < updated.height(); ++y) {
                    for (int x = 0; x < updated.width(); ++x) {
                        updated.setPixel(x, y, qRgb(x * 2, y * 2, (x * y) % 256));
                    }
                }
                mutationSucceeded =
                    updated.save(candidate) && QFileInfo(candidate).size() != originalBytes;
            } else if (change == 2) {
                QFile file(candidate);
                mutationSucceeded = file.open(QIODevice::ReadWrite) &&
                                    file.setFileTime(originalTime.addSecs(120),
                                                     QFileDevice::FileModificationTime);
                file.close();
                const QFileInfo observed(candidate);
                mutationSucceeded = mutationSucceeded && observed.size() == originalBytes &&
                                    observed.lastModified() != originalTime;
            }
        });

        QVERIFY(f.media.relinkMissingFolder(replacements.path()));
        QTRY_VERIFY_WITH_TIMEOUT(completionObserved && status.count() >= 2, 10'000);
        QVERIFY(mutationSucceeded);
        QCOMPARE(errors.count(), 0);
        const MediaAsset* loaded = f.project.project().asset(missing.id);
        QVERIFY(loaded);
        const QString summary = status.last().at(0).toString();
        if (change == 0) {
            QCOMPARE(loaded->filePath, candidate);
            QCOMPARE(loaded->status, MediaStatus::Online);
            QVERIFY(f.project.isModified());
            QCOMPARE(f.project.undoText(), QStringLiteral("Relink Missing Media"));
            QVERIFY(summary.startsWith(
                QStringLiteral("Relinked 2 missing media file(s), skipped 0 ")));
            QVERIFY(f.project.project().asset(second.id));
            QCOMPARE(f.project.project().asset(second.id)->filePath, secondCandidate);
            QCOMPARE(f.project.project().asset(second.id)->status, MediaStatus::Online);
            f.project.undo();
            QVERIFY(!f.project.isModified());
            QVERIFY(f.project.project().asset(missing.id));
            QVERIFY(f.project.project().asset(second.id));
            QCOMPARE(*f.project.project().asset(missing.id), missing);
            QCOMPARE(*f.project.project().asset(second.id), second);
            f.project.redo();
            QVERIFY(f.project.isModified());
            QVERIFY(f.project.project().asset(missing.id));
            QVERIFY(f.project.project().asset(second.id));
            QCOMPARE(f.project.project().asset(missing.id)->filePath, candidate);
            QCOMPARE(f.project.project().asset(second.id)->filePath, secondCandidate);
            QCOMPARE(f.project.project().asset(missing.id)->status, MediaStatus::Online);
            QCOMPARE(f.project.project().asset(second.id)->status, MediaStatus::Online);
        } else {
            QCOMPARE(*loaded, missing);
            QVERIFY(!f.project.isModified());
            QVERIFY(!f.project.canRedo());
            QVERIFY(summary.startsWith(
                QStringLiteral("Relinked 0 missing media file(s), skipped 1 ")));
            QVERIFY(summary.contains(QStringLiteral("1 replacement file(s) changed")));
        }
    }

    void freshScanAfterReplacementIsNotClearedByOldCancellation()
    {
        Fixture f;
        QSignalSpy errors(&f.media, &Controller::importProblems);
        bool newScanAccepted = false;
        bool replaced = false;
        connect(&f.media, &Controller::importingChanged, this, [&] {
            if (replaced && !newScanAccepted && !f.media.importing()) {
                newScanAccepted =
                    f.media.importFolder(m_settings.filePath(QStringLiteral("fresh-missing")));
            }
        });

        QVERIFY(f.media.importFolder(m_settings.filePath(QStringLiteral("old-missing"))));
        replaced = true;
        QVERIFY(f.project.newProject(0, QStringLiteral("Fresh project")));
        QVERIFY(newScanAccepted);
        QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, 10'000);
        QTRY_VERIFY_WITH_TIMEOUT(!f.media.importing(), 10'000);
        drainWorkers();
        QCOMPARE(errors.count(), 1);
        QCOMPARE(f.media.pendingImports(), 0);
        QVERIFY(f.project.project().media().empty());
    }
};

QTEST_MAIN(MediaControllerGenerationTest)
#include "tst_media_controller_generations.moc"
