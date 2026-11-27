#include "ms60_radar_driver.h"
#include "cane_protocol.h"
int ms60_uart1_init(uint32_t baudrate) { (void)baudrate; return 0; }
bool ms60_radar_read_filtered(uint16_t *out_dist_cm, uint8_t *out_state) {
    (void)out_dist_cm; (void)out_state;
    /* TODO(成员 2): 解析 MS60-1211S80M 串口数据并调用 radar_median_filter_5 滤波 */
    return false;
}