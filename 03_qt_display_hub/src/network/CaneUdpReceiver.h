#pragma once
/**
 * @file CaneUdpReceiver.h
 * @brief 监听 UDP :8888 接收成员 2 Hi3861 发送的雷达与外置 IMU JSON (成员 3 维护)
 */
#include <QObject>
#include <QUdpSocket>
#include "pathguard/core_types.h"

namespace pathguard {
class CaneUdpReceiver : public QObject {
    Q_OBJECT
public:
    explicit CaneUdpReceiver(uint16_t port = 8888, QObject* parent = nullptr);
signals:
    void canePacketReceived(bool hasImu, const pathguard::ImuSample& imu, const pathguard::RadarSample& radar);
private:
    QUdpSocket socket_;
};
}  // namespace pathguard