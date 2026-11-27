/**
 * @file cane_protocol.h
 * @brief 成员 2 (Hi3861) -> 成员 3 (电脑端 UDP:8888) 统一数据包格式与滑动中值滤波工具
 * @note 对应契约: contracts/02_hi3861_udp_protocol.md (支持带外置IMU与仅雷达双模式)
 */

#ifndef PATHGUARD_CANE_PROTOCOL_H
#define PATHGUARD_CANE_PROTOCOL_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PATHGUARD_UDP_PORT              8888
#define PATHGUARD_REPORT_PERIOD_MS      20      /* 50 Hz */
#define PATHGUARD_RADAR_NO_TARGET_CM    999     /* 无障碍约定值 */

typedef struct {
    uint32_t seq;
    uint32_t ts_ms;
    uint16_t dist_cm;     /* 滤波后前方障碍距离 (cm), 无目标填 999 */
    uint8_t radar_state;  /* 0=无目标, 1=运动/突发障碍, 2=静止障碍 */
    uint8_t has_imu;      /* 1=携带外置JY61P姿态数据, 0=仅雷达模式(配合鸿蒙手机IMU) */
    float ax_g, ay_g, az_g;
    float gz_deg_s;
    float roll_deg, pitch_deg, yaw_deg;
} CaneUdpPacket;

/** 5点滑动中值滤波辅助函数 (供成员 2 对毫米波雷达原始距离去飞点毛刺) */
static inline uint16_t radar_median_filter_5(uint16_t w0, uint16_t w1, uint16_t w2, uint16_t w3, uint16_t w4) {
    uint16_t a[5] = {w0, w1, w2, w3, w4};
    for (int i = 0; i < 4; ++i) {
        for (int j = i + 1; j < 5; ++j) {
            if (a[i] > a[j]) { uint16_t t = a[i]; a[i] = a[j]; a[j] = t; }
        }
    }
    return a[2];
}

/** 序列化为契约 02 规定的单行紧凑 JSON 字符串 */
static inline int cane_packet_to_json(const CaneUdpPacket *pkt, char *buf, size_t buf_size) {
    if (!pkt || !buf || buf_size == 0) return -1;
    return snprintf(
        buf, buf_size,
        "{\"seq\":%u,\"ts\":%u,\"d\":%u,\"st\":%u,\"has_imu\":%u,"
        "\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,\"gz\":%.1f,\"r\":%.1f,\"p\":%.1f,\"y\":%.1f}",
        pkt->seq, pkt->ts_ms,
        (unsigned int)pkt->dist_cm, (unsigned int)pkt->radar_state, (unsigned int)pkt->has_imu,
        pkt->ax_g, pkt->ay_g, pkt->az_g, pkt->gz_deg_s,
        pkt->roll_deg, pkt->pitch_deg, pkt->yaw_deg
    );
}

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_CANE_PROTOCOL_H */