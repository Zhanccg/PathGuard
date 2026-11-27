/**
 * @file ms60_radar_driver.h
 * @brief 觅感科技 MS60-1211S80M (60GHz 1T2R 毫米波雷达) 串口解析接口 (UART1: GPIO0 TX / GPIO1 RX)
 * @author 成员 A 负责实现
 */

#ifndef PATHGUARD_MS60_RADAR_DRIVER_H
#define PATHGUARD_MS60_RADAR_DRIVER_H

#include <stdint.h>
#include <stdbool.h>
#include "cane_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t distance_cm;       /* 最近有效障碍距离 (无目标为 PATHGUARD_RADAR_NO_TARGET_CM = 999) */
    CaneRadarState state;       /* 0=无目标, 1=运动障碍, 2=静止/微动障碍 */
    uint16_t signal_energy;     /* 回波能量强度 */
    uint32_t last_update_ms;
} Ms60RadarData;

/** 初始化 Hi3861 UART1 (默认 115200 8N1) */
int ms60_uart1_init(uint32_t baudrate);

/** 逐字节解析雷达串口帧，更新目标状态与厘米级测距 */
bool ms60_radar_parse_byte(uint8_t byte, Ms60RadarData *out_data);

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_MS60_RADAR_DRIVER_H */
