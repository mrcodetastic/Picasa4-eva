#include <QGuiApplication>
#include <QIcon>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QStandardPaths>
#include <QTranslator>
#include <QDir>

#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"
#include "cache/ThumbnailProvider.h"
#include "cache/MediaImageProvider.h"
#include "cache/OsmTileProvider.h"
#include "core/AppController.h"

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

    controller.reloadLibrary();
    scanner.scanAllWatchedFolders();

    QQmlApplicationEngine engine;
    engine.addImageProvider("thumb", thumbProvider);
    engine.addImageProvider("media", mediaProvider);
    engine.addImageProvider("osm", osmProvider);
    engine.rootContext()->setContextProperty("appController", &controller);
    engine.rootContext()->setContextProperty("appBuildTimestamp", QStringLiteral(__DATE__ " " __TIME__));

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
                     &app, []() { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    engine.loadFromModule("Picasa4Eva", "Main");
    return app.exec();
}
