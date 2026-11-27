#include "network/HarmonyWsServer.h"
#include <QJsonDocument>
#include <QJsonObject>

namespace pathguard {

HarmonyWsServer::HarmonyWsServer(uint16_t port, QObject* parent)
    : QObject(parent),
      server_(QStringLiteral("PathGuardWsServer"), QWebSocketServer::NonSecureMode, this) {
    server_.listen(QHostAddress::AnyIPv4, port);
    connect(&server_, &QWebSocketServer::newConnection, this, [this]() {
        while (auto* sock = server_.nextPendingConnection()) {
            clients_.append(sock);
            emit clientCountChanged(clients_.size());
            connect(sock, &QWebSocket::textMessageReceived, this, [this](const QString& msg) {
                const auto doc = QJsonDocument::fromJson(msg.toUtf8());
                if (doc.isObject() && doc.object().value("type").toString() == "cmd") {
                    emit commandReceived(doc.object().value("action").toString(), msg);
                }
            });
            connect(sock, &QWebSocket::disconnected, this, [this, sock]() {
                clients_.removeAll(sock);
                sock->deleteLater();
                emit clientCountChanged(clients_.size());
            });
        }
    });
}

void HarmonyWsServer::broadcastJsonText(const QString& jsonPayload) {
    for (auto* client : clients_) {
        client->sendTextMessage(jsonPayload);
    }
}

}  // namespace pathguard