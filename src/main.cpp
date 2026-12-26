#include <QCryptographicHash>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLocale>
#include <QLockFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QStandardPaths>
#include <QTranslator>
#include <QWindow>

#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"
#include "cache/ThumbnailProvider.h"
#include "cache/MediaImageProvider.h"
#include "cache/OsmTileProvider.h"
#include "core/AppController.h"
#ifdef ENABLE_CRASH_DIAGNOSTICS
#include "core/CrashDiagnostics.h"
#endif
#include "core/EmailDraftBuilder.h"

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("Picasa 4 (ever)");
    app.setWindowIcon(QIcon(":/resources/luminaphoto.png"));

    QTranslator translator;
    if (translator.load(QLocale(), QString(), QString(), ":/l10n")) {
        app.installTranslator(&translator);
    }

    QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dataDir);

    // Enforce a single running instance per user data directory
    const QString instanceKey = QStringLiteral("picasa4eva_")
        + QString::fromLatin1(QCryptographicHash::hash(dataDir.toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
    QLockFile instanceLock(dataDir + "/picasa4eva.lock");
    instanceLock.setStaleLockTime(0); // Only treat as stale if the owning PID is no longer alive
    if (!instanceLock.tryLock(100)) {
        QLocalSocket probe;
        probe.connectToServer(instanceKey, QIODevice::WriteOnly);
        if (probe.waitForConnected(500)) {
            probe.write("ACTIVATE\n");
            probe.waitForBytesWritten(500);
            probe.disconnectFromServer();
        }
        return 0;
    }

    QLocalServer::removeServer(instanceKey);
    QLocalServer instanceServer;
    instanceServer.listen(instanceKey);

#ifdef ENABLE_CRASH_DIAGNOSTICS
    CrashDiagnostics::install(dataDir);
#endif

    EmailDraftBuilder::cleanupStaleDrafts();

    DatabaseManager db;
    if (!db.initialize(dataDir + "/luminaphoto.db") && db.isSchemaIncompatible()) {
        const QString nativeDir = QDir::toNativeSeparators(dataDir);
        const QString msg = QObject::tr(
            "The database schema has changed. Please delete the database folder %1 and restart the application.")
            .arg(nativeDir);

        QQmlApplicationEngine errEngine;
        errEngine.rootContext()->setContextProperty("schemaErrorMessage", msg);
        errEngine.loadData(R"QML(
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: errWin
    visible: true
    width: 520
    height: 210
    minimumWidth: 440
    minimumHeight: 190
    title: qsTr("Database Schema Changed")
    color: "#f8fafc"
    flags: Qt.Dialog | Qt.WindowTitleHint | Qt.WindowCloseButtonHint
    onClosing: Qt.quit()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Rectangle {
                width: 38; height: 38; radius: 19
                color: "#fef3c7"; border.color: "#f59e0b"; border.width: 1
                Layout.alignment: Qt.AlignTop
                Label { anchors.centerIn: parent; text: "⚠"; font.pixelSize: 18; color: "#b45309" }
            }

            TextEdit {
                Layout.fillWidth: true
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                text: schemaErrorMessage
                font.pixelSize: 13
                color: "#0f172a"
            }
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("OK")
                implicitWidth: 96
                implicitHeight: 34
                highlighted: true
                onClicked: Qt.quit()
            }
        }
    }
}
)QML");
        app.exec();
        return 1;
    }

    auto* thumbProvider = new ThumbnailProvider(dataDir + "/thumbcache");
    auto* mediaProvider = new MediaImageProvider();
    auto* osmProvider = new OsmTileProvider(dataDir + "/osmcache");
    FolderScanner scanner(&db);
    AppController controller(&db, &scanner, thumbProvider, mediaProvider);

    controller.reloadLibrarySync();
    scanner.scanAllWatchedFolders();

    QQmlApplicationEngine engine;
    engine.addImageProvider("thumb", thumbProvider);
    engine.addImageProvider("media", mediaProvider);
    engine.addImageProvider("osm", osmProvider);
    engine.rootContext()->setContextProperty("appController", &controller);
    engine.rootContext()->setContextProperty("appBuildTimestamp", QStringLiteral(__DATE__ " " __TIME__));

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
                     &app, []() { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    QObject::connect(&instanceServer, &QLocalServer::newConnection, &app, [&instanceServer, &engine]() {
        while (QLocalSocket* client = instanceServer.nextPendingConnection()) {
            client->readAll();
            client->disconnectFromServer();
            client->deleteLater();
        }
        for (QObject* obj : engine.rootObjects()) {
            if (auto* win = qobject_cast<QWindow*>(obj)) {
                if (win->windowState() & Qt::WindowMinimized) {
                    win->showNormal();
                } else {
                    win->show();
                }
                win->raise();
                win->requestActivate();
                break;
            }
        }
    });

    engine.loadFromModule("Picasa4Eva", "Main");
    const int exitCode = app.exec();

    // Not left to ~AppController: `engine` and its image providers are destroyed before that.
    controller.shutdownBackgroundJobs();
    return exitCode;
}
