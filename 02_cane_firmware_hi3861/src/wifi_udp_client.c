/**
 * @file wifi_udp_client.c
 * @brief Hi3861 Wi-Fi STA 与 UDP 广播客户端实现 (成员 A 维护)
 */
#include "wifi_udp_client.h"

int cane_wifi_udp_init(const char *ssid, const char *password, uint16_t remote_port) {
    (void)ssid;
    (void)password;
    (void)remote_port;
    /* TODO(成员 A): 连接热点并创建启用 SO_BROADCAST 的 UDP socket */
    return 0;
}

int cane_udp_send_json(const char *json_payload, size_t len) {
    (void)json_payload;
    (void)len;
    /* TODO(成员 A): sendto() 广播发送至 255.255.255.255:8888 */
    return 0;
}