//第1块文件头+静态状态变量+小端拼接辅助函数
#include "jy61p_driver.h"
#include <stddef.h>
#include <string.h>
#ifndef PATHGUARD_HOST_TEST
#include "hi_errno.h"
#include "hi_io.h"
#include "hi_gpio.h"
#include "hi_uart.h"
#endif
static uint8_t s_rx_buf[11];//整针11字节（[0]-【0x55】,[1]-【0x51/0x52/0x53】,[2~9]-【传感器数据(X/y/z+温度)】，[10]-【校验和SUM】）
static uint8_t s_rx_buf_idx = 0;
#ifndef PATHGUARD_HOST_TEST
static bool s_uart2_inited = false;//标记UART2是否已初始化
#endif
static inline int16_t jy61p_make_int16(uint8_t lo, uint8_t hi) {
    return (int16_t)(((uint16_t)hi << 8) | (uint16_t)lo);
}//小端拼接辅助函数


//第2块函数实现
#ifndef PATHGUARD_HOST_TEST

    //配置GPIO为UART2 TX功能
    static int jy61p_uart2_gpio_init(void){
        hi_u32 ret=hi_gpio_init();
        if(ret!=HI_ERR_SUCCESS&&ret!=HI_ERR_GPIO_REPEAT_INIT){
            return -1;
        }

        //GPIO11
        if (hi_io_set_pull(HI_IO_NAME_GPIO_11, HI_IO_PULL_UP) != HI_ERR_SUCCESS) {
            return -1;
        }
        if (hi_io_set_func(HI_IO_NAME_GPIO_11, HI_IO_FUNC_GPIO_11_UART2_TXD) != HI_ERR_SUCCESS) {
            return -1;
        }
        if (hi_gpio_set_dir(HI_GPIO_IDX_11, HI_GPIO_DIR_OUT) != HI_ERR_SUCCESS) {
            return -1;
        }

        //GPIO12
        if (hi_io_set_pull(HI_IO_NAME_GPIO_12, HI_IO_PULL_UP) != HI_ERR_SUCCESS) {
            return -1;
        }
        if (hi_io_set_func(HI_IO_NAME_GPIO_12, HI_IO_FUNC_GPIO_12_UART2_RXD) != HI_ERR_SUCCESS) {
            return -1;
        }
        if (hi_gpio_set_dir(HI_GPIO_IDX_12, HI_GPIO_DIR_IN) != HI_ERR_SUCCESS) {
            return -1;
        }
    
        return 0;
    }
    #endif
    
    //入口参数检验+清理解析状态机下标
    int jy61p_uart2_init(uint32_t baudrate) {
        if(baudrate == 0U){
            return -1;
        }
        s_rx_buf_idx = 0;
        
        #ifndef PATHGUARD_HOST_TEST
            //配置gpio11/12复用+防重复初始化冲突
            if(jy61p_uart2_gpio_init()!=0){
                return -1;
                }
            if(s_uart2_inited==true){
                (void)hi_uart_deinit(HI_UART_IDX_2);
                    s_uart2_inited=false;
            }
            //配置UART2波特率+8N1+无流控   
            hi_uart_attribute attr = {0};
            attr.baud_rate = baudrate;
            attr.data_bits = HI_UART_DATA_BIT_8;
            attr.stop_bits = HI_UART_STOP_BIT_1;
            attr.parity = HI_UART_PARITY_NONE;

            //配置uart2扩展参数(非阻塞接收、512B 接收缓存、关闭DMA)
            hi_uart_extra_attr extra = {0};
            extra.rx_block = HI_UART_BLOCK_STATE_NONE_BLOCK;
            extra.tx_block = HI_UART_BLOCK_STATE_BLOCK;
            extra.rx_buf_size = 512;
            extra.tx_buf_size = 128;
            extra.rx_fifo_line = HI_FIFO_LINE_ONE_EIGHT;
            extra.rx_use_dma = HI_UART_NONE_DMA;
            extra.tx_use_dma = HI_UART_NONE_DMA;

            //打开UART2
            if(hi_uart_init(HI_UART_IDX_2, &attr, &extra) != HI_ERR_SUCCESS) {
                return -1;
            }
            s_uart2_inited = true;

        #endif
            return 0;
    }



bool jy61p_parse_byte(uint8_t byte, CaneUdpPacket *inout_pkt) {
    //空指针防护+帧头与类型识别（0-1）
    if(inout_pkt == NULL){
        return false;
    }
    if(s_rx_buf_idx == 0U){
        if(byte != 0x55U){
            return false;
        }
        s_rx_buf[0] = byte;
        s_rx_buf_idx = 1U;
        return false;
    }
    if(s_rx_buf_idx == 1U ) {
        if(byte >=0x51U && byte <= 0x53U){
            s_rx_buf[1] = byte;
            s_rx_buf_idx = 2U;
        }else if(byte == 0x55U){
            s_rx_buf[0] = byte;
            s_rx_buf_idx = 1U;
        }else{
            s_rx_buf_idx = 0U;
        }
        return false;
    }
    //数据接收（2-10）
    s_rx_buf[s_rx_buf_idx++] = byte;
    if(s_rx_buf_idx < 11U){
        return false;
    }
    //校验和验证
    uint8_t sum=0U;
    for(uint8_t i=0U;i<10U;i++){
        sum=(uint8_t)(sum+s_rx_buf[i]);
    }
    if(sum !=s_rx_buf[10]){
        s_rx_buf_idx = 0U;
        return false;
    }

    //数据解析
    switch(s_rx_buf[1]){
        case 0x51U:
            inout_pkt->ax_g = (float)jy61p_make_int16(s_rx_buf[2], s_rx_buf[3]) / 32768.0f * 16.0f;
            inout_pkt->ay_g = (float)jy61p_make_int16(s_rx_buf[4], s_rx_buf[5]) / 32768.0f * 16.0f;
            inout_pkt->az_g = (float)jy61p_make_int16(s_rx_buf[6], s_rx_buf[7]) / 32768.0f * 16.0f;
            break;
        case 0x52U:
            inout_pkt->gz_deg_s = (float)jy61p_make_int16(s_rx_buf[6], s_rx_buf[7]) / 32768.0f * 2000.0f;
            break;
        case 0x53U:
            inout_pkt->roll_deg = (float)jy61p_make_int16(s_rx_buf[2], s_rx_buf[3]) / 32768.0f * 180.0f;
            inout_pkt->pitch_deg = (float)jy61p_make_int16(s_rx_buf[4], s_rx_buf[5]) / 32768.0f * 180.0f;
            inout_pkt->yaw_deg = (float)jy61p_make_int16(s_rx_buf[6], s_rx_buf[7]) / 32768.0f * 180.0f;
            break;
        default:
            s_rx_buf_idx = 0U;
            return false;
    }
    inout_pkt->has_imu = 1U;
    s_rx_buf_idx = 0U;
    return true;
}