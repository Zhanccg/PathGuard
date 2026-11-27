#pragma once
/**
 * @file HarmonyWsServer.h
 * @brief WebSocket 0.0.0.0:9001 服务端，负责与成员 D 鸿蒙手机端双向同步 (成员 C 维护)
 * @note 对应契约: contracts/04_harmony_websocket_protocol.md
 */
#include <QObject>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QList>

namespace pathguard {

class HarmonyWsServer : public QObject {
    Q_OBJECT
public:
    explicit HarmonyWsServer(uint16_t port = 9001, QObject* parent = nullptr);
    void broadcastJsonText(const QString& jsonPayload);
    int clientCount() const { return clients_.size(); }

signals:
    void clientCountChanged(int count);
    void commandReceived(const QString& action, const QString& rawJson);

private:
    QWebSocketServer server_;
    QList<QWebSocket*> clients_;
};

}  // namespace pathguard