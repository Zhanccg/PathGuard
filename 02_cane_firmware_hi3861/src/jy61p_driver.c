/**
 * @file jy61p_driver.c
 * @brief 维特 JY61P 11字节串口帧状态机解析实现 (成员 A 维护)
 */
#include "jy61p_driver.h"

int jy61p_uart2_init(uint32_t baudrate) {
    (void)baudrate;
    /* TODO(成员 A): hi_io_set_func GPIO11/12 为 UART2 并调用 hi_uart_init */
    return 0;
}

bool jy61p_parse_byte(uint8_t byte, Jy61pData *out_data) {
    (void)byte;
    (void)out_data;
    /* TODO(成员 A): 解析 0x55 + (0x51加速度 / 0x52角速度 / 0x53欧拉角) + 8字节数据 + Sum校验 */
    return false;
}

int jy61p_reset_z_axis(void) {
    /* TODO(成员 A): 通过 UART2 发送 0xFF, 0xAA, 0x52 */
    return 0;
}