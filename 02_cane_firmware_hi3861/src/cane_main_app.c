/**
 * @file cane_main_app.c
 * @brief 智能导盲杖 Hi3861 主任务入口 (50Hz 融合打包上报至 PC UDP:8888)
 * @author 成员 A 负责实现
 */

#include "cane_protocol.h"
#include "jy61p_driver.h"
#include "ms60_radar_driver.h"
#include "wifi_udp_client.h"

/* TODO(成员 A): 在 OpenHarmony SYS_RUN(CaneMainEntry) 中启动:
 * 1. cane_wifi_udp_init("PathGuard_Net", "12345678", PATHGUARD_UDP_PORT);
 * 2. ms60_uart1_init(115200);  // GPIO0(TX1) / GPIO1(RX1)
 * 3. jy61p_uart2_init(115200); // GPIO11(TX2) / GPIO12(RX2)
 * 4. 每 20ms 调用 cane_packet_to_json() + cane_udp_send_json() 发送 1 帧数据
 */