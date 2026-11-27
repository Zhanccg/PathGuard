/**
 * @file cane_protocol.h
 * @brief 智能导盲杖 (Hi3861) -> PC 中心端 UDP 8888 报文协议定义
 * @note 对应契约文档: contracts/02_cane_udp_protocol.md (全员冻结接口)
 */

#ifndef PATHGUARD_CANE_PROTOCOL_H
#define PATHGUARD_CANE_PROTOCOL_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** PC 中心端监听端口与发送周期约定 */
#define PATHGUARD_UDP_PORT              8888
#define PATHGUARD_REPORT_PERIOD_MS      20      /* 50 Hz */
#define PATHGUARD_RADAR_NO_TARGET_CM    999     /* 无障碍物时的约定填充值 */

/** 毫米波雷达目标状态枚举 */
typedef enum {
    RADAR_STATE_NONE        = 0,  /* 前方安全无障碍 (dist_cm 必须置为 999) */
    RADAR_STATE_MOVING_OBS  = 1,  /* 检出显著/运动障碍物 */
    RADAR_STATE_STATIC_OBS  = 2   /* 检出微动/静止障碍物 */
} CaneRadarState;

/** 导盲杖单帧融合采集结构体 (JY61P + MS60-1211S80M) */
typedef struct {
    uint32_t seq;         /* 递增包序号 */
    uint32_t ts_ms;       /* 系统开机毫秒时间戳 */
    float ax_g;           /* JY61P X轴加速度 (单位: g) */
    float ay_g;           /* JY61P Y轴加速度 (单位: g) */
    float az_g;           /* JY61P Z轴加速度 (单位: g) */
    float gz_deg_s;       /* JY61P Z轴角速度 (单位: deg/s) */
    float roll_deg;       /* JY61P 卡尔曼横滚角 [-180, 180] */
    float pitch_deg;      /* JY61P 卡尔曼俯仰角 [-90, 90] */
    float yaw_deg;        /* JY61P 六轴偏航角   [-180, 180] */
    uint16_t dist_cm;     /* MS60 毫米波雷达前向距离 (cm), 无目标填 999 */
    uint8_t radar_state;  /* 见 CaneRadarState 枚举 */
} CaneUdpPacket;

/**
 * @brief 将采集结构体序列化为契约规定的紧凑单行 JSON 字符串
 * @return 写入 buf 的字节长度 (不含 '\0')
 */
static inline int cane_packet_to_json(const CaneUdpPacket *pkt, char *buf, size_t buf_size)
{
    if (!pkt || !buf || buf_size == 0) {
        return -1;
    }
    return snprintf(
        buf, buf_size,
        "{\"seq\":%u,\"ts\":%u,\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,"
        "\"gz\":%.1f,\"r\":%.1f,\"p\":%.1f,\"y\":%.1f,\"d\":%u,\"st\":%u}",
        pkt->seq, pkt->ts_ms,
        pkt->ax_g, pkt->ay_g, pkt->az_g,
        pkt->gz_deg_s,
        pkt->roll_deg, pkt->pitch_deg, pkt->yaw_deg,
        (unsigned int)pkt->dist_cm, (unsigned int)pkt->radar_state
    );
}

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_CANE_PROTOCOL_H */
