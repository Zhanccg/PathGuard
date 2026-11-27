#include "wifi_udp_client.h"
int cane_wifi_udp_init(const char *ssid, const char *password, uint16_t port) {
    (void)ssid; (void)password; (void)port; return 0;
}
int cane_udp_send_json(const char *json_payload, size_t len) {
    (void)json_payload; (void)len; return 0;
}