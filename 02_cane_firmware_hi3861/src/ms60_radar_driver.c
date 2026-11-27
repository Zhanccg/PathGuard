/**
 * @file ms60_radar_driver.c
 * @brief 觅感 MS60-1211S80M 60GHz 毫米波雷达 UART1 解析实现 (成员 A 维护)
 */
#include "ms60_radar_driver.h"

int ms60_uart1_init(uint32_t baudrate) {
    (void)baudrate;
    /* TODO(成员 A): hi_io_set_func GPIO0/1 为 UART1 并调用 hi_uart_init */
    return 0;
}

bool ms60_radar_parse_byte(uint8_t byte, Ms60RadarData *out_data) {
    (void)byte;
    (void)out_data;
    /* TODO(成员 A): 解析雷达目标状态与距离，无目标时将 distance_cm 置为 PATHGUARD_RADAR_NO_TARGET_CM (999) */
    return false;
}