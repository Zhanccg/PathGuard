#ifndef PATHGUARD_MS60_RADAR_DRIVER_H
#define PATHGUARD_MS60_RADAR_DRIVER_H
#include <stdint.h>
#include <stdbool.h>
int ms60_uart1_init(uint32_t baudrate);
bool ms60_radar_read_filtered(uint16_t *out_dist_cm, uint8_t *out_state);
#endif