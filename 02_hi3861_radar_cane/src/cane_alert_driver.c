/**
 * @file cane_alert_driver.c
 * @brief 成员 2 Hi3861 主板无源蜂鸣器硬件 PWM5 分级报警驱动实现
 * @note 对应普中 Hi3861 原理图：
 *       1) 主板 BZ1 无源蜂鸣器经 ULN2003D(IN6->OUT6) 接 VCC5，控制端引出在排针 P1 的 BP 脚；
 *       2) 使用 1 根杜邦线把排针 "14" (GPIO14) 接到 "BP"，利用 Hi3861 硬件 PWM5 输出 2.5~3.6kHz 方波；
 *       3) 相比普中例程 bsp_beep.c 的阻塞 usleep 翻转，硬件 PWM5 零 CPU 占用且绝不拖慢 50Hz 主循环；
 *       4) 静音时停止 PWM5 并切换为普通 GPIO 输出强低电平 0V，保证 ULN2003D 完全关断不发热。
 */

#include "cane_alert_driver.h"  /* 本模块对外接口声明 */
#include "cane_protocol.h"      /* 引入 PATHGUARD_RADAR_NO_TARGET_CM (999) */
#include <stddef.h>             /* 引入 NULL */

#ifndef PATHGUARD_HOST_TEST     /* 仅在 Hi3861 交叉编译时引入海思 SDK 硬件头文件，方便宿主机 gcc 单测 */
#include "hi_errno.h"           /* HI_ERR_SUCCESS / HI_ERR_GPIO_REPEAT_INIT */
#include "hi_io.h"              /* GPIO14 复用与下拉宏 */
#include "hi_gpio.h"            /* GPIO 方向与低电平关断接口 */
#include "hi_pwm.h"             /* Hi3861 硬件 PWM 驱动 (PWM_CLK_160M / HI_PWM_PORT_PWM5) */
#include "hi_task.h"            /* hi_sleep 用于开机自检短延时 */
#endif

/* ==================== 1. 无源蜂鸣器硬件引脚宏 ==================== */
#ifndef PATHGUARD_HOST_TEST
/* 沿用普中官方 bsp_beep.h 约定 IO14，使用 1 根杜邦线把排针 "14" 短接到 "BP" */
#define CANE_BEEP_IO_NAME       HI_IO_NAME_GPIO_14
#define CANE_BEEP_GPIO_IDX      HI_GPIO_IDX_14
#define CANE_BEEP_FUNC_GPIO     HI_IO_FUNC_GPIO_14_GPIO
#define CANE_BEEP_FUNC_PWM      HI_IO_FUNC_GPIO_14_PWM5_OUT
#define CANE_BEEP_PWM_PORT      HI_PWM_PORT_PWM5
#endif

/* ==================== 2. 硬件 PWM5 音调分频参数（基于 PWM_CLK_160M = 160 MHz） ==================== */
/*
 * Hi3861 SDK hi_pwm_start(port, duty, freq_div) 规则（已核对 hi_pwm.h / hi_pwm.c）：
 *   输出方波频率 = 160,000,000 Hz / freq_div   (freq_div 范围 1..65535)
 *   输出方波占空比 = duty / freq_div           (无源蜂鸣器取 50% 占空比即 freq_div / 2 声音最响亮)
 */
#define CANE_BEEP_DIV_SELF_TEST 59259U  /* 160MHz / 59259 ≈ 2700 Hz（无源蜂鸣器谐振清脆自检音） */
#define CANE_BEEP_DIV_FAR       64000U  /* 160MHz / 64000 = 2500 Hz（远距预警低音） */
#define CANE_BEEP_DIV_NEAR      53333U  /* 160MHz / 53333 ≈ 3000 Hz（中距警告中音） */
#define CANE_BEEP_DIV_DANGER    44444U  /* 160MHz / 44444 ≈ 3600 Hz（近距危急高音） */

/* ==================== 3. 三级障碍物距离门限与鸣响节奏参数（最远 1.5m 起响） ==================== */
#define CANE_ALERT_FAR_MAX_CM        100U   /* <= 120cm (1.5m) 启动一级远距预警 (>150cm 或 999 保持静音) */
#define CANE_ALERT_NEAR_MAX_CM       500U   /* <= 100cm (1.0m) 升级为二级中距警告 */
#define CANE_ALERT_DANGER_MAX_CM     15U    /* <=  50cm (0.5m) 升级为三级近距危急 */
#define CANE_ALERT_HYSTERESIS_CM     10U    /* 降档回差迟滞 (cm)：防临界距离抖动来回变调 (退档多拉开10cm) */

/* 各等级鸣响周期与每周期内发声时长 (ms) */
#define CANE_FAR_PERIOD_MS           900U   /* 一级预警 (101~150cm)：每 0.90 秒响 1 声 */
#define CANE_FAR_ON_MS               140U   /* 一级预警：响 140ms，静 760ms */

#define CANE_NEAR_PERIOD_MS          420U   /* 二级警告 (51~100cm)：每 0.42 秒响 1 声 */
#define CANE_NEAR_ON_MS              150U   /* 二级警告：响 150ms，静 270ms */

#define CANE_DANGER_STATIC_PERIOD_MS 200U   /* 三级危急 (<=50cm 静止)：每 0.20 秒极速急报 1 声 */
#define CANE_DANGER_STATIC_ON_MS     120U   /* 三级危急 (<=50cm 静止)：响 120ms，静 80ms（运动障碍持续长鸣） */

/* ==================== 4. 模块私有状态变量 ==================== */
static bool s_alert_inited = false;                 /* 标记蜂鸣器硬件是否已完成初始化 */
static CaneAlertLevel s_alert_level = CANE_ALERT_NONE; /* 当前生效的报警等级 */
static uint8_t s_last_radar_state = 0U;             /* 上一帧雷达动静状态（用于检测静止/运动切换） */
static uint32_t s_phase_start_ms = 0U;              /* 当前报警节奏计时起点（毫秒） */

/* 硬件输出状态缓存：只在开关或音调真正变化时才写底层寄存器，避免重复重启 PWM 导致破音 */
static bool s_hw_beep_on = false;                   /* 蜂鸣器当前是否处于发声状态 */
static uint16_t s_hw_beep_div = 0U;                 /* 蜂鸣器当前分频值 */

/* ==================== 5. 底层硬件控制封装 ==================== */

/* 底层控制无源蜂鸣器：enable=true 时切 PWM5 输出 50% 占空比方波；false 时停 PWM 并拉死为低电平 0V */
static void cane_hw_set_beep(bool enable, uint16_t freq_div) {
    if (!enable || freq_div == 0U) {
        if (!s_hw_beep_on && s_hw_beep_div == 0U) {
            return;                                 /* 已处于静音状态，无需重复操作寄存器 */
        }
#ifndef PATHGUARD_HOST_TEST
        (void)hi_pwm_stop(CANE_BEEP_PWM_PORT);      /* 停止硬件 PWM5 方波输出 */
        /* 切回普通 GPIO 输出强制低电平 0V，保证 ULN2003D 达林顿管完全截止，杜绝线圈直流发热 */
        (void)hi_io_set_func(CANE_BEEP_IO_NAME, CANE_BEEP_FUNC_GPIO);
        (void)hi_gpio_set_dir(CANE_BEEP_GPIO_IDX, HI_GPIO_DIR_OUT);
        (void)hi_gpio_set_ouput_val(CANE_BEEP_GPIO_IDX, HI_GPIO_VALUE0);
#endif
        s_hw_beep_on = false;                       /* 更新状态缓存 */
        s_hw_beep_div = 0U;
        return;
    }

    if (s_hw_beep_on && s_hw_beep_div == freq_div) {
        return;                                     /* 正在以相同音调发声，跳过重复配置 */
    }
#ifndef PATHGUARD_HOST_TEST
    /* 切换 GPIO14 复用为 PWM5 输出，并以 50% 占空比启动硬件方波 */
    (void)hi_io_set_func(CANE_BEEP_IO_NAME, CANE_BEEP_FUNC_PWM);
    const hi_u16 half_duty = (hi_u16)(freq_div / 2U); /* 50% 占空比驱动无源蜂鸣器声音最响 */
    (void)hi_pwm_start(CANE_BEEP_PWM_PORT, (half_duty == 0U) ? 1U : half_duty, (hi_u16)freq_div);
#endif
    s_hw_beep_on = true;                            /* 更新状态缓存 */
    s_hw_beep_div = freq_div;
}

/* 根据滤波距离、雷达状态与当前档位判定新报警等级（带 10cm 降档迟滞，升档零延迟、退档防抖跳音） */
static CaneAlertLevel cane_classify_alert(uint16_t dist_cm, uint8_t radar_state,
                                          CaneAlertLevel cur_level) {
    /* 雷达无目标或占位值 999 时立即归安全区静音，不拖尾 */
    if (radar_state == 0U || dist_cm == 0U || dist_cm == PATHGUARD_RADAR_NO_TARGET_CM) {
        return CANE_ALERT_NONE;
    }
    /* 已在某档时，退回低一档需比入门限多拉开 CANE_ALERT_HYSTERESIS_CM (10cm) */
    const uint16_t danger_th = (cur_level >= CANE_ALERT_DANGER)
        ? (uint16_t)(CANE_ALERT_DANGER_MAX_CM + CANE_ALERT_HYSTERESIS_CM)
        : CANE_ALERT_DANGER_MAX_CM;
    const uint16_t near_th = (cur_level >= CANE_ALERT_NEAR)
        ? (uint16_t)(CANE_ALERT_NEAR_MAX_CM + CANE_ALERT_HYSTERESIS_CM)
        : CANE_ALERT_NEAR_MAX_CM;
    const uint16_t far_th = (cur_level >= CANE_ALERT_FAR)
        ? (uint16_t)(CANE_ALERT_FAR_MAX_CM + CANE_ALERT_HYSTERESIS_CM)
        : CANE_ALERT_FAR_MAX_CM;

    if (dist_cm <= danger_th) {
        return CANE_ALERT_DANGER;                   /* <= 50cm (退档 > 60cm)：三级危急 */
    }
    if (dist_cm <= near_th) {
        return CANE_ALERT_NEAR;                     /* 51~100cm (退档 > 110cm)：二级警告 */
    }
    if (dist_cm <= far_th) {
        return CANE_ALERT_FAR;                      /* 101~150cm (退档 > 160cm)：一级预警 */
    }
    return CANE_ALERT_NONE;                         /* > 150cm (退档 > 160cm)：安全静音 */
}

/* ==================== 6. 对外接口实现 ==================== */

/* 初始化无源蜂鸣器 (GPIO14 / PWM5)，上电默认输出低电平静音 */
int cane_alert_init(void) {
    s_alert_level = CANE_ALERT_NONE;                /* 复位报警等级 */
    s_last_radar_state = 0U;                        /* 复位动静状态记录 */
    s_phase_start_ms = 0U;                          /* 复位节拍计时 */
    s_hw_beep_on = false;                           /* 复位状态缓存 */
    s_hw_beep_div = 0U;

#ifndef PATHGUARD_HOST_TEST
    /* 1. 初始化 GPIO 子系统（允许其他模块此前已初始化过） */
    const hi_u32 gpio_ret = hi_gpio_init();
    if (gpio_ret != HI_ERR_SUCCESS && gpio_ret != HI_ERR_GPIO_REPEAT_INIT) {
        return -1;
    }

    /* 2. 配置无源蜂鸣器引脚 GPIO14：启用下拉并输出低电平 0V，防止上电瞬间误鸣 */
    if (hi_io_set_pull(CANE_BEEP_IO_NAME, HI_IO_PULL_DOWN) != HI_ERR_SUCCESS ||
        hi_io_set_func(CANE_BEEP_IO_NAME, CANE_BEEP_FUNC_GPIO) != HI_ERR_SUCCESS ||
        hi_gpio_set_dir(CANE_BEEP_GPIO_IDX, HI_GPIO_DIR_OUT) != HI_ERR_SUCCESS ||
        hi_gpio_set_ouput_val(CANE_BEEP_GPIO_IDX, HI_GPIO_VALUE0) != HI_ERR_SUCCESS) {
        return -1;
    }

    /* 3. 初始化硬件 PWM5 并锁定 160MHz 基准时钟（随后保持停止，有障碍时再开启） */
    if (hi_pwm_set_clock(PWM_CLK_160M) != HI_ERR_SUCCESS ||
        hi_pwm_init(CANE_BEEP_PWM_PORT) != HI_ERR_SUCCESS) {
        return -1;
    }
    (void)hi_pwm_stop(CANE_BEEP_PWM_PORT);
#endif

    s_alert_inited = true;                          /* 标记初始化就绪 */
    return 0;
}

/* 开机短促鸣响自检：滴一声 (2700Hz)，方便确认 IO14 <-> BP 接线正常 */
void cane_alert_self_test(uint32_t duration_ms) {
    if (!s_alert_inited || duration_ms == 0U) {
        return;                                     /* 未初始化或时长为 0 直接跳过 */
    }
    cane_hw_set_beep(true, CANE_BEEP_DIV_SELF_TEST); /* 启动 2700Hz 自检提示音 */
#ifndef PATHGUARD_HOST_TEST
    hi_sleep(duration_ms);                          /* 开机阶段短延时（建议 150ms） */
#endif
    cane_hw_set_beep(false, 0U);                    /* 自检结束恢复静音 */
}

/* 立即关闭蜂鸣器并复位状态 */
void cane_alert_stop(void) {
    s_alert_level = CANE_ALERT_NONE;                /* 等级归零 */
    s_last_radar_state = 0U;
    cane_hw_set_beep(false, 0U);                    /* 停 PWM5 并拉低 IO14 */
}

/* 非阻塞分级报警状态机：在 50Hz 主循环中每 20ms 调用一次，零延时不阻塞主线程 */
void cane_alert_update(uint16_t dist_cm, uint8_t radar_state, uint32_t now_ms) {
    if (!s_alert_inited) {
        return;                                     /* 未初始化时保护返回 */
    }

    const CaneAlertLevel next_level = cane_classify_alert(dist_cm, radar_state, s_alert_level);

    /* 1. 安全区：立刻静音 */
    if (next_level == CANE_ALERT_NONE) {
        cane_alert_stop();
        return;
    }

    /* 2. 当报警等级或目标动静状态变化时重置节奏起点，确保第一时间立刻响起 */
    if (next_level != s_alert_level || radar_state != s_last_radar_state) {
        s_alert_level = next_level;
        s_last_radar_state = radar_state;
        s_phase_start_ms = now_ms;
    }

    /* 3. 按当前报警等级查表确定音调、周期与发声时长 */
    uint16_t beep_div = CANE_BEEP_DIV_FAR;
    uint32_t period_ms = CANE_FAR_PERIOD_MS;
    uint32_t on_ms = CANE_FAR_ON_MS;
    bool continuous_on = false;

    if (s_alert_level == CANE_ALERT_DANGER) {
        beep_div = CANE_BEEP_DIV_DANGER;            /* 3600Hz 急促高音 */
        if (radar_state == 1U) {
            continuous_on = true;                   /* <=100cm 运动/逼近障碍 -> 持续长鸣 */
        } else {
            period_ms = CANE_DANGER_STATIC_PERIOD_MS; /* <=100cm 静止障碍 -> 200ms 极速急报 */
            on_ms = CANE_DANGER_STATIC_ON_MS;
        }
    } else if (s_alert_level == CANE_ALERT_NEAR) {
        beep_div = CANE_BEEP_DIV_NEAR;              /* 3000Hz 中音 */
        period_ms = CANE_NEAR_PERIOD_MS;            /* 460ms 中速周期 */
        on_ms = CANE_NEAR_ON_MS;
    } else {
        beep_div = CANE_BEEP_DIV_FAR;               /* 2500Hz 舒缓低音 */
        period_ms = CANE_FAR_PERIOD_MS;             /* 1000ms 慢速周期 */
        on_ms = CANE_FAR_ON_MS;
    }

    /* 4. 按当前时刻在周期内的相对相位决定本拍开或关（无符号减法免疫 uint32 回绕） */
    bool active_now = continuous_on;
    if (!continuous_on) {
        const uint32_t elapsed = (uint32_t)(now_ms - s_phase_start_ms);
        active_now = ((elapsed % period_ms) < on_ms);
    }

    /* 5. 驱动主板无源蜂鸣器 */
    cane_hw_set_beep(active_now, beep_div);
}

/* 返回当前生效的报警等级供串口日志与 OLED 显示 */
CaneAlertLevel cane_alert_get_level(void) {
    return s_alert_level;
}

#ifdef PATHGUARD_HOST_TEST
/* 仅供宿主机单元测试读取当前模拟的无源蜂鸣器输出状态（不编入板端固件） */
void cane_alert_host_get_hw_state(bool *out_beep_on, uint16_t *out_beep_div) {
    if (out_beep_on != NULL) {
        *out_beep_on = s_hw_beep_on;
    }
    if (out_beep_div != NULL) {
        *out_beep_div = s_hw_beep_div;
    }
}
#endif
