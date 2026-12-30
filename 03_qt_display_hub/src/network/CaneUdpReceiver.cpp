#include "network/CaneUdpReceiver.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>
#include <algorithm>
#include <cmath>

namespace pathguard {

namespace {

BoardGaitPacket parseBoardGait(const QJsonObject& o, bool hasImu) {
    BoardGaitPacket gait;
    gait.clean_a = o.value("clean_a").toDouble(-1.0);
    gait.present = o.contains("step_ts") || o.contains("step_span");
    if (!gait.present || !hasImu) return gait;
    const auto readU32 = [&](const char* key, uint32_t& value) {
        const double x = o.value(key).toDouble(-1);
        if (x < 0 || x > UINT32_MAX || std::floor(x) != x) return false;
        value = static_cast<uint32_t>(x);
        return true;
    };
    uint32_t ts;
    const int moving = o.value("mv").toInt(-1);
    gait.moving = moving == 1;
    gait.probability = o.value("mvp").toDouble(-1);
    gait.span_g = o.value("step_span").toDouble(-1);
    gait.valid = (moving == 0 || moving == 1) &&
                 gait.probability >= 0 && gait.probability <= 1 && gait.span_g >= 0 &&
                 readU32("ts", ts) && readU32("steps", gait.steps) && readU32("step_ts", gait.step_ms);
    return gait;
}

void fillQuaternionFromEuler(ImuSample& imu) {
    const double half_roll = DegToRad(imu.roll_deg) * 0.5;
    const double half_pitch = DegToRad(imu.pitch_deg) * 0.5;
    const double half_yaw = DegToRad(imu.yaw_deg) * 0.5;
    const double cr = std::cos(half_roll), sr = std::sin(half_roll);
    const double cp = std::cos(half_pitch), sp = std::sin(half_pitch);
    const double cy = std::cos(half_yaw), sy = std::sin(half_yaw);
    imu.q0 = cr * cp * cy + sr * sp * sy;
    imu.q1 = sr * cp * cy - cr * sp * sy;
    imu.q2 = cr * sp * cy + sr * cp * sy;
    imu.q3 = cr * cp * sy - sr * sp * cy;
}

ImuSource parseMountSource(const QJsonValue& mountVal) {
    if (mountVal.isString()) {
        const QString s = mountVal.toString().toLower();
        if (s.contains(QStringLiteral("waist"))) return ImuSource::WaistExternalImu;
        if (s.contains(QStringLiteral("phone"))) return ImuSource::AndroidPhoneImu;
        return ImuSource::CaneExternalImu;
    }
    if (mountVal.isDouble()) {
        const int m = mountVal.toInt(0);
        if (m == static_cast<int>(ImuSource::WaistExternalImu))
            return ImuSource::WaistExternalImu;
        if (m == static_cast<int>(ImuSource::AndroidPhoneImu))
            return ImuSource::AndroidPhoneImu;
    }
    return ImuSource::CaneExternalImu;
}

}  // namespace

CaneUdpReceiver::CaneUdpReceiver(uint16_t port, QObject* parent)
    : QObject(parent), port_(port) {
    timeout_timer_ = new QTimer(this);
    timeout_timer_->setInterval(300);
    connect(timeout_timer_, &QTimer::timeout,
            this, &CaneUdpReceiver::onTimeoutCheck);

    sim_timer_ = new QTimer(this);
    sim_timer_->setInterval(100);  // 契约建议 50Hz
    connect(sim_timer_, &QTimer::timeout,
            this, &CaneUdpReceiver::onSimTick);
}

CaneUdpReceiver::~CaneUdpReceiver() {
    stop();
}

void CaneUdpReceiver::start() {
    if (started_) return;

    const bool ok = socket_.bind(
        QHostAddress::AnyIPv4, port_,
        QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
    if (!ok) {
        qWarning() << "CaneUdpReceiver bind failed on port" << port_
                   << "error:" << socket_.errorString();
        return;
    }

    connect(&socket_, &QUdpSocket::readyRead,
            this, &CaneUdpReceiver::onReadyRead);
    started_ = true;
    last_rx_ms_ = QDateTime::currentMSecsSinceEpoch();
    timeout_timer_->start();
    if (sim_enabled_) sim_timer_->start();
}

void CaneUdpReceiver::stop() {
    timeout_timer_->stop();
    sim_timer_->stop();
    if (socket_.state() != QAbstractSocket::UnconnectedState) {
        socket_.close();
    }
    started_ = false;
}

void CaneUdpReceiver::setSimulationEnabled(bool enabled) {
    sim_enabled_ = enabled;
    if (enabled && started_) sim_timer_->start();
    else sim_timer_->stop();
}

void CaneUdpReceiver::setOnline(bool online) {
    if (online_ == online) return;
    online_ = online;
    emit onlineChanged(online_);
}

void CaneUdpReceiver::recordPacketStats(int bytes, qint64 nowMs) {
    ++received_count_;

    if (rx_window_start_ms_ == 0) {
        rx_window_start_ms_ = nowMs;
    }
    ++rx_window_packets_;
    rx_window_bytes_ += static_cast<quint64>(bytes > 0 ? bytes : 0);

    const qint64 elapsedMs = nowMs - rx_window_start_ms_;
    if (elapsedMs >= 1000) {
        const double seconds = static_cast<double>(elapsedMs) / 1000.0;
        rate_hz_ = static_cast<double>(rx_window_packets_) / seconds;
        throughput_kbps_ =
            (static_cast<double>(rx_window_bytes_) / 1024.0) / seconds;
        rx_window_start_ms_ = nowMs;
        rx_window_packets_ = 0;
        rx_window_bytes_ = 0;
    }

    const quint64 total = received_count_ + lost_count_;
    loss_rate_ = (total > 0)
        ? (static_cast<double>(lost_count_) * 100.0 /
           static_cast<double>(total))
        : 0.0;
}

void CaneUdpReceiver::onReadyRead() {
    while (socket_.hasPendingDatagrams()) {
        QByteArray datagram(static_cast<int>(socket_.pendingDatagramSize()), 0);
        socket_.readDatagram(datagram.data(), datagram.size());

        last_rx_ms_ = QDateTime::currentMSecsSinceEpoch();
        setOnline(true);

        const auto doc = QJsonDocument::fromJson(datagram);
        if (!doc.isObject()) continue;
        const auto o = doc.object();

        // 契约 02 v2.1：seq / ts / d / st / ang / has_imu / ax ay az gx gy gz r p y / q0..q3
        const quint32 seq = static_cast<quint32>(o.value("seq").toDouble(0));
        if (last_seq_ != 0 && seq > last_seq_ + 1) {
            lost_count_ += (seq - last_seq_ - 1);
        }
        last_seq_ = seq;
        recordPacketStats(static_cast<int>(datagram.size()), last_rx_ms_);

        const bool hasImu = o.value("has_imu").toInt(0) != 0;

        ImuSample imu{};
        imu.source = parseMountSource(o.value("mount"));
        imu.timestamp_ms = static_cast<uint64_t>(o.value("ts").toDouble(0));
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
            fillQuaternionFromEuler(imu);
        }

        RadarSample radar{};
        radar.timestamp_ms = imu.timestamp_ms;
        // 契约 02：d 单位 cm；无障碍填 999；st = 0/1/2；ang = 相对雷达法线水平偏角 (-28~+28°)
        radar.dist_cm = static_cast<uint16_t>(o.value("d").toInt(999));
        radar.state = static_cast<uint8_t>(o.value("st").toInt(0));
        if (radar.dist_cm >= 900 || radar.state == 0) {
            radar.azimuth_deg = 0.0;
        } else {
            const double ang = o.value(QStringLiteral("ang")).toDouble(0.0);
            radar.azimuth_deg = std::clamp(ang, -28.0, 28.0);
        }

        emit canePacketReceived(hasImu, imu, radar, parseBoardGait(o, hasImu));
    }
}

void CaneUdpReceiver::onTimeoutCheck() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (online_ && (now - last_rx_ms_ > 1500)) {
        rate_hz_ = 0.0;
        throughput_kbps_ = 0.0;
        rx_window_start_ms_ = 0;
        rx_window_packets_ = 0;
        rx_window_bytes_ = 0;
        setOnline(false);
    }
}

void CaneUdpReceiver::onSimTick() {
    sim_t_ms_ += 20;

    ImuSample imu{};
    imu.source = ImuSource::CaneExternalImu;
    imu.timestamp_ms = static_cast<uint64_t>(sim_t_ms_);
    imu.ax_g = 0.0;
    imu.ay_g = 0.0;
    imu.az_g = 1.0;
    imu.gz_deg_s = 0.0;
    imu.roll_deg = 0.0;
    imu.pitch_deg = -42.0;
    imu.yaw_deg = 45.0 + 5.0 * std::sin(sim_t_ms_ * 0.001);

    RadarSample radar{};
    radar.timestamp_ms = imu.timestamp_ms;
    radar.dist_cm = 175;  // 1.75m；可切 80 测试紧急停步
    radar.state = 1;

    last_rx_ms_ = QDateTime::currentMSecsSinceEpoch();
    recordPacketStats(160, last_rx_ms_);
    setOnline(true);
    emit canePacketReceived(true, imu, radar, BoardGaitPacket{});
}

}  // namespace pathguard
