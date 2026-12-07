#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>

#include "DemoViewportModel.h"

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("Picasa 3 Anchor + Recycled Viewport Demo");

    // Instantiate the model with 500 synthetic collections (~100,000 photos).
    // Notice startup is instantaneous because 0 photos are allocated up front.
    DemoViewportModel model;

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("demoModel", &model);

    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed,
        &app, []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection
    );

    engine.loadFromModule("RecycledViewportDemo", "Main");
    return app.exec();
}
