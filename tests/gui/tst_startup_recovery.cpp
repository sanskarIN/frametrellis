// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors

#include "core/ids.h"
#include "engine/mlt_runtime.h"
#include "project/project_serializer.h"
#include "ui/app_controller.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QtQml/qqmlextensionplugin.h>

Q_IMPORT_QML_PLUGIN(FrameTrellisPlugin)

using namespace ft;

class StartupRecoveryTest : public QObject
{
    Q_OBJECT

private:
    static QQuickItem* findItem(QQuickItem* root, const QString& name)
    {
        if (root->objectName() == name) {
            return root;
        }
        for (QQuickItem* child : root->childItems()) {
            if (QQuickItem* found = findItem(child, name)) {
                return found;
            }
        }
        return nullptr;
    }

    static QPoint centreOf(QQuickItem* item)
    {
        return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
    }

private slots:
    void failedStartupRecoveryCanOfferOlderBackup()
    {
        // Fresh process, settings and recovery directory; no other editor window
        // can retain activation or share the pending startup recovery candidate.
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("FrameTrellisTests"));
        QCoreApplication::setApplicationName(QStringLiteral("tst_startup_recovery-") + createId());
        const QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const QString autosaveDir = ui::ProjectController::autosaveDirectory();
        QVERIFY(QDir().mkpath(autosaveDir));
        const QDir dir(autosaveDir);
        const Project older = Project::createNew(QStringLiteral("Older startup backup"), {});
        const QString olderFile = dir.filePath(older.id() + QStringLiteral(".ftproj"));
        const QString broken = dir.filePath(QStringLiteral("interrupted.ftproj"));
        const auto removeFixtures = qScopeGuard([&] {
            QFile::remove(olderFile);
            QFile::remove(olderFile + QStringLiteral(".json"));
            QFile::remove(broken);
            QDir().rmdir(autosaveDir);
            QDir().rmdir(QFileInfo(autosaveDir).absolutePath());
        });
        QVERIFY(project_format::saveToFile(older, olderFile));
        {
            QFile file(olderFile);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-120),
                                     QFileDevice::FileModificationTime));
        }
        {
            QFile file(broken);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("interrupted") > 0);
        }

        const Status status = engine::MltRuntime::initialize();
        QVERIFY(status);
        const auto stopEngine = qScopeGuard([] {
            QThreadPool::globalInstance()->waitForDone();
            engine::MltRuntime::shutdown();
        });
        ui::AppController app(status, QStringLiteral(FT_RENDER_HELPER));
        QQmlApplicationEngine qml;
        qml.addImageProvider(QStringLiteral("ft-thumbnail"), app.createThumbnailProvider());
        qml.addImageProvider(QStringLiteral("ft-waveform"), app.createWaveformProvider());
        qml.setInitialProperties({{QStringLiteral("app"), QVariant::fromValue(&app)}});
        qml.loadFromModule("FrameTrellis", "Main");
        QVERIFY(!qml.rootObjects().isEmpty());
        QQuickWindow* window = qobject_cast<QQuickWindow*>(qml.rootObjects().first());
        QVERIFY(window);
        const auto hideWindow = qScopeGuard([&] { window->hide(); });
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QObject* recovery = window->findChild<QObject*>(QStringLiteral("recoveryDialog"));
        QObject* error = window->findChild<QObject*>(QStringLiteral("messageBox"));
        QVERIFY(recovery);
        QVERIFY(error);
        QTRY_VERIFY(recovery->property("visible").toBool());
        QCOMPARE(app.project()->recovery().value(QStringLiteral("autosavePath")).toString(),
                 broken);
        const Id initialId = app.project()->project().id();
        QQuickItem* recover =
            findItem(window->contentItem(), QStringLiteral("recoveryDialogAccept"));
        QVERIFY(recover);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centreOf(recover));
        QTRY_VERIFY(error->property("visible").toBool());
        QVERIFY(!recovery->property("visible").toBool());
        QCOMPARE(app.project()->project().id(), initialId);
        QVERIFY2(error->property("message").toString().contains(QStringLiteral("left untouched")),
                 "Recovery error must explain that the failed backup is retained");
        QVERIFY(QMetaObject::invokeMethod(error, "accept"));
        QTRY_VERIFY(recovery->property("visible").toBool());
        QCOMPARE(app.project()->recovery().value(QStringLiteral("autosavePath")).toString(),
                 olderFile);
        recover = findItem(window->contentItem(), QStringLiteral("recoveryDialogAccept"));
        QVERIFY(recover);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centreOf(recover));
        QTRY_COMPARE(app.project()->project().id(), older.id());
        QVERIFY(app.project()->isModified());
        QFile failed(broken);
        QVERIFY(failed.open(QIODevice::ReadOnly));
        QCOMPARE(failed.readAll(), QByteArray("interrupted"));
        window->hide();
        QTRY_VERIFY(!window->isVisible());
    }
};

int main(int argc, char** argv)
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QGuiApplication app(argc, argv);
    StartupRecoveryTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_startup_recovery.moc"
