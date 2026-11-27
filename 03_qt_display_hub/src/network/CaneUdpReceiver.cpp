#include "network/CaneUdpReceiver.h"
#include <QJsonDocument>
#include <QJsonObject>

namespace pathguard {
CaneUdpReceiver::CaneUdpReceiver(uint16_t port, QObject* parent) : QObject(parent) {
    socket_.bind(QHostAddress::AnyIPv4, port, QUdpSocket::ShareAddress);
    connect(&socket_, &QUdpSocket::readyRead, this, [this]() {
        while (socket_.hasPendingDatagrams()) {
            QByteArray datagram(static_cast<int>(socket_.pendingDatagramSize()), 0);
            socket_.readDatagram(datagram.data(), datagram.size());
            const auto doc = QJsonDocument::fromJson(datagram);
            if (!doc.isObject()) continue;
            const auto o = doc.object();

            const bool hasImu = o.value("has_imu").toInt(1) != 0;
            ImuSample imu{};
            imu.source = ImuSource::CaneExternalImu;
            imu.timestamp_ms = static_cast<uint64_t>(o.value("ts").toDouble());
            imu.ax_g = o.value("ax").toDouble();
            imu.ay_g = o.value("ay").toDouble();
            imu.az_g = o.value("az").toDouble(1.0);
            imu.gz_deg_s = o.value("gz").toDouble();
            imu.roll_deg = o.value("r").toDouble();
            imu.pitch_deg = o.value("p").toDouble(-42.0);
            imu.yaw_deg = o.value("y").toDouble();

            RadarSample radar{};
            radar.timestamp_ms = imu.timestamp_ms;
            radar.dist_cm = static_cast<uint16_t>(o.value("d").toInt(999));
            radar.state = static_cast<uint8_t>(o.value("st").toInt(0));

            emit canePacketReceived(hasImu, imu, radar);
        }
    });
}
}  // namespace pathguard