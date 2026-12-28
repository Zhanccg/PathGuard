#pragma once
/**
 * @file CaneUdpReceiver.h
 * @brief 监听 UDP :8888 接收成员 2 Hi3861 数据（契约 02）
 */
#include <QObject>
#include <QUdpSocket>
#include <QTimer>
#include "pathguard/board_gait.h"

namespace pathguard {
class CaneUdpReceiver : public QObject {
    Q_OBJECT
public:
    explicit CaneUdpReceiver(uint16_t port = 8888, QObject* parent = nullptr);
    ~CaneUdpReceiver() override;

    bool isOnline() const { return online_; }
    double packetRateHz() const { return rate_hz_; }
    double throughputKBps() const { return throughput_kbps_; }
    double lossRate() const { return loss_rate_; }
    quint64 lostCount() const { return lost_count_; }

public slots:
    void start();
    void stop();
    void setSimulationEnabled(bool enabled);

signals:
    void canePacketReceived(bool hasImu,
                            const pathguard::ImuSample& imu,
                            const pathguard::RadarSample& radar,
                            const pathguard::BoardGaitPacket& gait);
    void onlineChanged(bool online);

private slots:
    void onReadyRead();
    void onTimeoutCheck();
    void onSimTick();

private:
    void setOnline(bool online);
    void recordPacketStats(int bytes, qint64 nowMs);

    QUdpSocket socket_;
    QTimer* timeout_timer_{nullptr};
    QTimer* sim_timer_{nullptr};
    uint16_t port_{8888};
    qint64 last_rx_ms_{0};
    bool online_{false};
    bool started_{false};
    bool sim_enabled_{false};

    quint32 last_seq_{0};
    quint64 lost_count_{0};
    quint64 received_count_{0};
    qint64 sim_t_ms_{0};

    // 1 秒滑动窗口统计：包速率 / 吞吐量 / 丢包率
    qint64 rx_window_start_ms_{0};
    quint32 rx_window_packets_{0};
    quint64 rx_window_bytes_{0};
    double rate_hz_{0.0};
    double throughput_kbps_{0.0};
    double loss_rate_{0.0};
};
}  // namespace pathguard
