/**
 * @file cane_alert_driver.h
 * @brief 成员 2 Hi3861 障碍物无源蜂鸣器分级报警驱动对外接口
 * @note 对应普中 Hi3861 官方开发板硬件（已核对原理图与 bsp_beep.h）：
 *       - 主板自带无源蜂鸣器 (BZ1, 经 ULN2003D 驱动): GPIO14 (PWM5) --1根杜邦线短接排针--> BP
 */

#ifndef PATHGUARD_CANE_ALERT_DRIVER_H
#define PATHGUARD_CANE_ALERT_DRIVER_H

#include <stdbool.h>    /* 引入 bool */
#include <stdint.h>     /* 引入 uint8_t / uint16_t / uint32_t */

#ifdef __cplusplus
extern "C" {
#endif

/* 障碍物距离分级报警等级枚举 */
typedef enum {
    CANE_ALERT_NONE   = 0,  /* 安全区：无目标(st=0) 或 距离 > 150cm / 999 -> 静音 */
    CANE_ALERT_FAR    = 1,  /* 一级预警：101~150cm -> 慢速间歇鸣响 (900ms 周期, 2500Hz) */
    CANE_ALERT_NEAR   = 2,  /* 二级警告： 51~100cm -> 中速急促鸣响 (420ms 周期, 3000Hz) */
    CANE_ALERT_DANGER = 3   /* 三级危急： <= 50cm  -> 运动目标持续长鸣 / 静止目标极速急报 (3600Hz) */
} CaneAlertLevel;

/**
 * @brief 初始化主板无源蜂鸣器 (GPIO14 / PWM5)，默认静音且拉低 0V 防止线圈发热
 * @return 0 表示成功，-1 表示失败
 */
int cane_alert_init(void);

/**
 * @brief 开机短促鸣响自检（阻塞 duration_ms 毫秒后自动静音，仅在启动初始化阶段调用一次）
 * @param duration_ms 自检持续时长（毫秒，建议 150ms）
 */
void cane_alert_self_test(uint32_t duration_ms);

/**
 * @brief 按当前雷达滤波距离与状态非阻塞更新无源蜂鸣器输出（供 50Hz 主循环每 20ms 调用）
 * @param dist_cm     MS60 滤波后障碍物距离 (cm)，无目标为 999
 * @param radar_state 雷达状态码 (0=无目标, 1=运动/突发障碍, 2=静止障碍)
 * @param now_ms      当前系统开机毫秒时间戳
 */
void cane_alert_update(uint16_t dist_cm, uint8_t radar_state, uint32_t now_ms);

/**
 * @brief 立即关闭无源蜂鸣器并复位状态
 */
void cane_alert_stop(void);

/**
 * @brief 查询当前生效的分级报警等级（便于串口日志与 OLED 状态显示）
 */
CaneAlertLevel cane_alert_get_level(void);

#ifdef __cplusplus
}
#endif

#endif /* PATHGUARD_CANE_ALERT_DRIVER_H */
