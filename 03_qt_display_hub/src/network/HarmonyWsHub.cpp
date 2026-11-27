#include "network/HarmonyWsHub.h"
#include <QJsonDocument>
#include <QJsonObject>

namespace pathguard {
HarmonyWsHub::HarmonyWsHub(uint16_t port, QObject* parent)
    : QObject(parent),
      server_(QStringLiteral("PathGuardHub"), QWebSocketServer::NonSecureMode, this) {
    server_.listen(QHostAddress::AnyIPv4, port);
    connect(&server_, &QWebSocketServer::newConnection, this, [this]() {
        while (auto* sock = server_.nextPendingConnection()) {
            clients_.append(sock);
            connect(sock, &QWebSocket::textMessageReceived, this, [this](const QString& msg) {
                const auto doc = QJsonDocument::fromJson(msg.toUtf8());
                if (!doc.isObject()) return;
                const auto o = doc.object();
                const QString type = o.value("type").toString();
                if (type == "cmd") {
                    emit clientCmdReceived(o.value("action").toString(), msg);
                } else if (type == "phone_imu") {
                    ImuSample imu{};
                    imu.source = ImuSource::HarmonyPhoneImu;
                    imu.timestamp_ms = static_cast<uint64_t>(o.value("ts").toDouble());
                    imu.ax_g = o.value("ax").toDouble();
                    imu.ay_g = o.value("ay").toDouble();
                    imu.az_g = o.value("az").toDouble(1.0);
                    imu.gz_deg_s = o.value("gz").toDouble();
                    imu.roll_deg = o.value("r").toDouble();
                    imu.pitch_deg = o.value("p").toDouble();
                    imu.yaw_deg = o.value("y").toDouble();
                    emit phoneImuReceived(imu);
                }
            });
            connect(sock, &QWebSocket::disconnected, this, [this, sock]() {
                clients_.removeAll(sock);
                sock->deleteLater();
            });
        }
    });
}
void HarmonyWsHub::broadcastJson(const QString& jsonText) {
    for (auto* c : clients_) c->sendTextMessage(jsonText);
}
}  // namespace pathguard