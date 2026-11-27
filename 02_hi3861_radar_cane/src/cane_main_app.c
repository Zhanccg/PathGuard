/**
 * @file cane_main_app.c
 * @brief 成员 2 主程序入口：串口读取毫米波雷达(滤波) + 可选外置JY61P -> Wi-Fi UDP 实时发往电脑端
 */
#include "cane_protocol.h"
#include "ms60_radar_driver.h"
#include "jy61p_driver.h"
#include "wifi_udp_client.h"
/* TODO(成员 2): 实现 Wi-Fi 连接、UART1/UART2 采集与 50Hz cane_packet_to_json 发送循环 */