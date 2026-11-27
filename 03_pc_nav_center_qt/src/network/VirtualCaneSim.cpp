#include "network/VirtualCaneSim.h"
#include <cmath>

namespace pathguard {

VirtualCaneSim::VirtualCaneSim(QObject* parent) : QObject(parent) {
    timer_.setInterval(20);  // 50 Hz
    connect(&timer_, &QTimer::timeout, this, [this]() {
        const double t = seq_ * 0.02;
        CaneImuRadarSample s{};
        s.seq = ++seq_;
        s.timestamp_ms = seq_ * 20;
        s.az_g = 1.0 + 0.35 * std::sin(2.0 * kPi * 1.6 * t);   // 模拟 1.6Hz 迈步加速度起伏
        s.yaw_deg = 18.0 * std::sin(2.0 * kPi * 0.8 * t);      // 模拟 ±18度 左右自然扫杖
        s.pitch_deg = -42.0;
        s.radar_dist_cm = 999;
        s.radar_state = 0;
        emit simulatedSampleReady(s);
    });
}

void VirtualCaneSim::setRunning(bool running) {
    if (running) timer_.start();
    else timer_.stop();
}

}  // namespace pathguard