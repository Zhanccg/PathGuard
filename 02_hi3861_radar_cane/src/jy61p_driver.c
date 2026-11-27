#include "jy61p_driver.h"
int jy61p_uart2_init(uint32_t baudrate) { (void)baudrate; return 0; }
bool jy61p_parse_byte(uint8_t byte, CaneUdpPacket *inout_pkt) {
    (void)byte; (void)inout_pkt;
    /* TODO(成员 2): 解析维特 JY61P 0x55 0x51/0x52/0x53 帧并置 has_imu = 1 */
    return false;
}