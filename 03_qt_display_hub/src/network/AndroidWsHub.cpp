#include "network/AndroidWsHub.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>
#include <QAbstractSocket>
#include <cmath>

namespace pathguard {

namespace {

void fillPhoneQuaternionFromEuler(ImuSample& imu) {
    const double hr = DegToRad(imu.roll_deg) * 0.5;
    const double hp = DegToRad(imu.pitch_deg) * 0.5;
    const double hy = DegToRad(imu.yaw_deg) * 0.5;
    const double cr = std::cos(hr), sr = std::sin(hr);
    const double cp = std::cos(hp), sp = std::sin(hp);
    const double cy = std::cos(hy), sy = std::sin(hy);
    imu.q0 = cr * cp * cy + sr * sp * sy;
    imu.q1 = sr * cp * cy - cr * sp * sy;
    imu.q2 = cr * sp * cy + sr * cp * sy;
    imu.q3 = cr * cp * sy - sr * sp * cy;
}

}  // namespace

AndroidWsHub::AndroidWsHub(uint16_t port, QObject* parent)
    : QObject(parent),
      server_(QStringLiteral("PathGuardHub"),
              QWebSocketServer::NonSecureMode, this) {
    if (!server_.listen(QHostAddress::AnyIPv4, port)) {
        qWarning() << "AndroidWsHub listen failed on port" << port
                   << "error:" << server_.errorString();
        return;
    }

    connect(&server_, &QWebSocketServer::newConnection, this, [this]() {
        while (auto* sock = server_.nextPendingConnection()) {
            clients_.append(sock);

            connect(sock, &QWebSocket::textMessageReceived, this,
                    [this](const QString& msg) {
                const auto doc = QJsonDocument::fromJson(msg.toUtf8());
                if (!doc.isObject()) return;
                const auto o = doc.object();
                const QString type = o.value("type").toString();

                if (type == QStringLiteral("cmd")) {
                    // 契约 04: {"type":"cmd","action":"set_destination","payload":{...}}
                    emit clientCmdReceived(
                        o.value("action").toString(),
                        o.value("payload").toObject());
                } else if (type == QStringLiteral("user_sync")) {
                    // 契约 04 扩展：用户档案同步/拉取/删除，交给控制器落盘
                    emit clientUserSyncReceived(
                        o.value("action").toString(), o);
                } else if (type == QStringLiteral("phone_imu")) {
                    // 契约 04: 单位已为 g / deg/s / deg
                    ImuSample imu{};
                    imu.source = ImuSource::AndroidPhoneImu;
                    imu.timestamp_ms = static_cast<uint64_t>(
                        o.value("ts").toDouble(0));
                    imu.ax_g = o.value("ax").toDouble(0.0);
                    imu.ay_g = o.value("ay").toDouble(0.0);
                    imu.az_g = o.value("az").toDouble(0.0);
                    imu.gx_deg_s = o.value("gx").toDouble(0.0);
                    imu.gy_deg_s = o.value("gy").toDouble(0.0);
                    imu.gz_deg_s = o.value("gz").toDouble(0.0);
                    imu.roll_deg = o.value("r").toDouble(0.0);
                    imu.pitch_deg = o.value("p").toDouble(0.0);
                    imu.yaw_deg = o.value("y").toDouble(0.0);
                    if (o.contains(QStringLiteral("q0"))) {
                        imu.q0 = o.value("q0").toDouble(1.0);
                        imu.q1 = o.value("q1").toDouble(0.0);
                        imu.q2 = o.value("q2").toDouble(0.0);
                        imu.q3 = o.value("q3").toDouble(0.0);
                    } else {
                        fillPhoneQuaternionFromEuler(imu);
                    }
                    emit phoneImuReceived(imu);
                } else if (type == QStringLiteral("tts_report")) {
                    // 平板实时上行：使用者实际听到的语音播报文本
                    emit ttsReportReceived(
                        o.value("text").toString(),
                        o.value("source").toString(QStringLiteral("ui")),
                        o.value("priority").toString(QStringLiteral("normal")));
                }
            });

            connect(sock, &QWebSocket::disconnected, this, [this, sock]() {
                clients_.removeAll(sock);
                sock->deleteLater();
                emit clientConnectionChanged(!clients_.isEmpty());
            });

            emit clientConnectionChanged(true);
        }
    });
}

AndroidWsHub::~AndroidWsHub() {
    for (auto* c : clients_) {
        if (c) {
            c->close();
            c->deleteLater();
        }
    }
    clients_.clear();
    server_.close();
}

void AndroidWsHub::broadcastJson(const QString& jsonText) {
    for (auto* c : clients_) {
        if (c && c->state() == QAbstractSocket::ConnectedState) {
            c->sendTextMessage(jsonText);
        }
    }
}

void AndroidWsHub::broadcastObject(const QJsonObject& obj) {
    broadcastJson(QString::fromUtf8(
        QJsonDocument(obj).toJson(QJsonDocument::Compact)));
}

void AndroidWsHub::sendSceneMeta(const QString& sceneId,
                                 const QString& sceneName,
                                 int widthPx, int heightPx,
                                 double resolutionM,
                                 double originXM, double originYM,
                                 const QString& mapPngBase64,
                                 const QList<QJsonObject>& pois) {
    QJsonObject mapInfo;
    mapInfo["widthPx"] = widthPx;
    mapInfo["heightPx"] = heightPx;
    mapInfo["resolutionM"] = resolutionM;
    mapInfo["originXM"] = originXM;
    mapInfo["originYM"] = originYM;

    QJsonArray poiArr;
    for (const auto& p : pois) poiArr.append(p);

    QJsonObject obj;
    obj["type"] = QStringLiteral("scene_meta");
    obj["sceneId"] = sceneId;
    obj["sceneName"] = sceneName;
    obj["mapInfo"] = mapInfo;
    obj["mapPngBase64"] = mapPngBase64;
    obj["pois"] = poiArr;
    broadcastObject(obj);
}

void AndroidWsHub::sendNavState(const QJsonObject& navStateObj) {
    QJsonObject obj = navStateObj;
    obj["type"] = QStringLiteral("nav_state");
    broadcastObject(obj);
}

void AndroidWsHub::sendUserProfile(const QJsonObject& profileObj) {
    QJsonObject obj = profileObj;
    obj["type"] = QStringLiteral("user_profile");
    broadcastObject(obj);
}

void AndroidWsHub::sendUserSyncAck(const QString& userId, bool ok, int places,
                                   qint64 serverSavedAt) {
    QJsonObject obj;
    obj["type"] = QStringLiteral("user_sync_ack");
    obj["userId"] = userId;
    obj["ok"] = ok;
    obj["places"] = places;
    obj["serverSavedAt"] = static_cast<double>(serverSavedAt);
    broadcastObject(obj);
}

void AndroidWsHub::sendUserStats(const QString& userId, const QJsonObject& gaitObj) {
    QJsonObject obj;
    obj["type"] = QStringLiteral("user_stats");
    obj["userId"] = userId;
    obj["ts"] = static_cast<double>(QDateTime::currentMSecsSinceEpoch());
    obj["gait"] = gaitObj;
    broadcastObject(obj);
}

}  // namespace pathguard