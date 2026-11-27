#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include "core/AppController.h"
#include "ui_bridge/MapQuickItem.h"

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    qmlRegisterType<pathguard::MapQuickItem>("PathGuardUI", 1, 0, "MapQuickItem");

    pathguard::AppController controller;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("appController", &controller);
    engine.loadFromModule("PathGuardUI", "Main");
    if (engine.rootObjects().isEmpty()) return -1;
    return app.exec();
}