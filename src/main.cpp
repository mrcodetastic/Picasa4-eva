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
    app.setOrganizationName("Picasa 4 (ever)");
    app.setApplicationName("Picasa 4 (ever)");
    app.setWindowIcon(QIcon(":/resources/luminaphoto.png"));

    QTranslator translator;
    if (translator.load(QLocale(), QString(), QString(), ":/l10n")) {
        app.installTranslator(&translator);
    }

    QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dataDir);

    DatabaseManager db;
    db.initialize(dataDir + "/luminaphoto.db");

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
