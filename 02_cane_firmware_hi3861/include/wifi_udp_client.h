/**
 * @file wifi_udp_client.h
 * @brief Hi3861 2.4GHz Wi-Fi STA 连接与 UDP 8888 广播/单播发送接口
 * @author 成员 A 负责实现
 */

#ifndef PATHGUARD_WIFI_UDP_CLIENT_H
#define PATHGUARD_WIFI_UDP_CLIENT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 连接手机 2.4GHz 热点 (例如 SSID: "PathGuard_Net") 并初始化广播 UDP Socket */
int cane_wifi_udp_init(const char *ssid, const char *password, uint16_t remote_port);

/** 向局域网 255.255.255.255:8888 (或指定目标 IP) 非阻塞发送一帧 JSON 报文 */
int cane_udp_send_json(const char *json_payload, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_WIFI_UDP_CLIENT_H */
