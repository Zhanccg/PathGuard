#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include "hub/DisplayHubController.h"
#include "render/MapQuickItem.h"

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    qmlRegisterType<pathguard::MapQuickItem>("PathGuardUI", 1, 0, "MapQuickItem");
    pathguard::DisplayHubController hub;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("hub", &hub);
    engine.loadFromModule("PathGuardUI", "Main");
    return engine.rootObjects().isEmpty() ? -1 : app.exec();
}