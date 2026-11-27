/**
 * @file jy61p_driver.h
 * @brief 维特智能 JY61P 六轴卡尔曼姿态模块串口解析接口 (UART2: GPIO11 TX / GPIO12 RX)
 * @author 成员 A 负责实现
 */

#ifndef PATHGUARD_JY61P_DRIVER_H
#define PATHGUARD_JY61P_DRIVER_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float ax_g, ay_g, az_g;
    float gx_deg_s, gy_deg_s, gz_deg_s;
    float roll_deg, pitch_deg, yaw_deg;
    uint32_t last_update_ms;
} Jy61pData;

/** 初始化 Hi3861 UART2 引脚复用与波特率 (115200 / 9600 8N1) */
int jy61p_uart2_init(uint32_t baudrate);

/** 逐字节喂入状态机解析 0x55 0x51/0x52/0x53 11字节定长帧，解析出完整角度包返回 true */
bool jy61p_parse_byte(uint8_t byte, Jy61pData *out_data);

/** 发送 Z 轴航向硬归零指令 (0xFF 0xAA 0x52) */
int jy61p_reset_z_axis(void);

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_JY61P_DRIVER_H */
