#pragma once
/**
 * @file HarmonyWsHub.h
 * @brief WebSocket :9001 数据中转服务：向鸿蒙端推送 scene_meta/nav_state，接收 cmd 与 phone_imu
 */
#include <QObject>
#include <QWebSocket>
#include <QWebSocketServer>
#include "pathguard/core_types.h"

namespace pathguard {
class HarmonyWsHub : public QObject {
    Q_OBJECT
public:
    explicit HarmonyWsHub(uint16_t port = 9001, QObject* parent = nullptr);
    void broadcastJson(const QString& jsonText);
signals:
    void clientCmdReceived(const QString& action, const QString& rawJson);
    void phoneImuReceived(const pathguard::ImuSample& phoneImu);
private:
    QWebSocketServer server_;
    QList<QWebSocket*> clients_;
};
}  // namespace pathguard