#pragma once
/**
 * @file CaneUdpServer.h
 * @brief 监听 UDP 0.0.0.0:8888 接收 Hi3861 导盲杖 50Hz JSON 数据包 (成员 C 维护)
 * @note 对应契约: contracts/02_cane_udp_protocol.md
 */
#include <QObject>
#include <QUdpSocket>
#include "pathguard/core_types.h"

namespace pathguard {

class CaneUdpServer : public QObject {
    Q_OBJECT
public:
    explicit CaneUdpServer(uint16_t port = 8888, QObject* parent = nullptr);

signals:
    void sampleReceived(const pathguard::CaneImuRadarSample& sample);

private slots:
    void onReadyRead();

private:
    QUdpSocket socket_;
};

}  // namespace pathguard