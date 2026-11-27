#ifndef PATHGUARD_JY61P_DRIVER_H
#define PATHGUARD_JY61P_DRIVER_H
#include <stdint.h>
#include <stdbool.h>
#include "cane_protocol.h"
int jy61p_uart2_init(uint32_t baudrate);
bool jy61p_parse_byte(uint8_t byte, CaneUdpPacket *inout_pkt);
#endif