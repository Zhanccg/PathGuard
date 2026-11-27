#include "network/CaneUdpServer.h"
#include <QJsonDocument>
#include <QJsonObject>

namespace pathguard {

CaneUdpServer::CaneUdpServer(uint16_t port, QObject* parent) : QObject(parent) {
    socket_.bind(QHostAddress::AnyIPv4, port, QUdpSocket::ShareAddress);
    connect(&socket_, &QUdpSocket::readyRead, this, &CaneUdpServer::onReadyRead);
}

void CaneUdpServer::onReadyRead() {
    while (socket_.hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(static_cast<int>(socket_.pendingDatagramSize()));
        socket_.readDatagram(datagram.data(), datagram.size());

        const auto doc = QJsonDocument::fromJson(datagram);
        if (!doc.isObject()) continue;
        const QJsonObject obj = doc.object();

        CaneImuRadarSample s{};
        s.seq = static_cast<uint32_t>(obj.value("seq").toInt());
        s.timestamp_ms = static_cast<uint64_t>(obj.value("ts").toDouble());
        s.ax_g = obj.value("ax").toDouble();
        s.ay_g = obj.value("ay").toDouble();
        s.az_g = obj.value("az").toDouble(1.0);
        s.gz_deg_s = obj.value("gz").toDouble();
        s.roll_deg = obj.value("r").toDouble();
        s.pitch_deg = obj.value("p").toDouble(-42.0);
        s.yaw_deg = obj.value("y").toDouble();
        s.radar_dist_cm = static_cast<uint16_t>(obj.value("d").toInt(999));
        s.radar_state = static_cast<uint8_t>(obj.value("st").toInt(0));

        emit sampleReceived(s);
    }
}

}  // namespace pathguard