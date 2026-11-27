#ifndef PATHGUARD_WIFI_UDP_CLIENT_H
#define PATHGUARD_WIFI_UDP_CLIENT_H
#include <stdint.h>
#include <stddef.h>
int cane_wifi_udp_init(const char *ssid, const char *password, uint16_t port);
int cane_udp_send_json(const char *json_payload, size_t len);
#endif