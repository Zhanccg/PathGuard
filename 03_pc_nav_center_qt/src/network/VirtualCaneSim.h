#pragma once
/**
 * @file VirtualCaneSim.h
 * @brief 无硬件虚拟导盲杖发生器：模拟 50Hz 步态正弦波、左右扫杖与突发障碍测距 (成员 C 维护)
 */
#include <QObject>
#include <QTimer>
#include "pathguard/core_types.h"

namespace pathguard {

class VirtualCaneSim : public QObject {
    Q_OBJECT
public:
    explicit VirtualCaneSim(QObject* parent = nullptr);
    void setRunning(bool running);

signals:
    void simulatedSampleReady(const pathguard::CaneImuRadarSample& sample);

private:
    QTimer timer_;
    uint32_t seq_{0};
};

}  // namespace pathguard