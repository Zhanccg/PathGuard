#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QFileInfo>

#include "hub/DisplayHubController.h"
#include "render/MapQuickItem.h"
#include "render/PointCloudGeometry.h"
#include "network/CaneUdpReceiver.h"
#include "network/AndroidWsHub.h"

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    // 数据默认落盘到系统应用数据目录（.../PathGuard/PathGuardHub/：pathguard.db + users/<userId>.json），可用 PATHGUARD_USER_DIR 覆盖
    QCoreApplication::setOrganizationName(QStringLiteral("PathGuard"));
    QCoreApplication::setApplicationName(QStringLiteral("PathGuardHub"));

    qRegisterMetaType<pathguard::ImuSample>("pathguard::ImuSample");
    qRegisterMetaType<pathguard::RadarSample>("pathguard::RadarSample");

    qmlRegisterType<pathguard::MapQuickItem>(
        "PathGuardUI", 1, 0, "MapQuickItem");
    qmlRegisterType<pathguard::PointCloudGeometry>(
        "PathGuardUI", 1, 0, "PointCloudGeometry");

    pathguard::CaneUdpReceiver cane(8888);
    pathguard::AndroidWsHub android(9001);
    pathguard::DisplayHubController hub;

    hub.bindNetwork(&cane, &android);

    // 无硬件联调时可打开：
    // cane.setSimulationEnabled(true);
    cane.start();

    QString scenePath = qEnvironmentVariable("PATHGUARD_SCENE");
    if (scenePath.isEmpty()) {
#ifdef PATHGUARD_SOURCE_DIR
        scenePath = QStringLiteral(PATHGUARD_SOURCE_DIR) +
                    "/01_slam_and_algo/slam_rtabmap/maps/room_aligned_pois.json";
#endif
    }
    if (scenePath.isEmpty() || !QFileInfo::exists(scenePath)) {
        qWarning() << "main: scene json not found, fallback to placeholder:" << scenePath;
        hub.loadScene(QString());
    } else if (!hub.loadScene(scenePath)) {
        qWarning() << "main: loadScene failed:" << scenePath;
        hub.loadScene(QString());
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("hub", &hub);
    engine.rootContext()->setContextProperty("android", &android);
    engine.rootContext()->setContextProperty("cane", &cane);

    engine.loadFromModule("PathGuardUI", "Main");
    return engine.rootObjects().isEmpty() ? -1 : app.exec();
}