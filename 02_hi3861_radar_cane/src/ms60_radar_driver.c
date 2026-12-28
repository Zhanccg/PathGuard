/**
 * @file ms60_radar_driver.c
 * @brief 成员 2 MS60-1211S80M 60GHz 毫米波雷达 UART1 驱动、0x30 毫米级主动查询 + 0x5A 兼容解析与 5 点中值滤波
 * @note 实板实测验证结论（2026-12-22）：
 *       - 雷达固件版本 sw_ver=v0.5.0, hw_ver=v1.1，实际波特率固定为 115200bps (8N1)；
 *       - 不输出 0x5A 主动流，而是对 HCI 3.2.6 指令 `58 30 00 88 00` 毫秒级回复 25 字节 `59 30 14 <20B fmcw_det_info_t> <CHK16>`；
 *       - 实测真包 `59 30 14 01 04 F2 00 07 00 ... 10 10 ... 3C 03` 解出 range=242mm(24cm), angle=+7°, rb_conf=16/16！
 * @note 对应硬件接线：UART1 (GPIO0 TX -> 雷达 P7/RX 绿线, GPIO1 RX -> 雷达 P8/TX 蓝线)
 * @note 严格遵循冻结头文件 include/ms60_radar_driver.h 与契约 02（无目标或 >500cm 统一输出 d=999, st=0）
 */

#include "ms60_radar_driver.h"  /* 冻结驱动接口: ms60_uart1_init / ms60_radar_read_filtered */
#include "cane_protocol.h"      /* 契约常量与内联 5 点中值滤波函数 radar_median_filter_5 */
#include <stddef.h>             /* 引入 NULL / size_t */
#include <stdio.h>              /* 引入 printf 输出诊断抓包信息 */
#include <string.h>             /* 引入 memmove / memset */

#ifndef PATHGUARD_HOST_TEST     /* 仅在 Hi3861 交叉编译时引入海思 SDK 硬件头文件，方便宿主机 gcc 单测 */
#include "hi_errno.h"           /* HI_ERR_SUCCESS / HI_ERR_GPIO_REPEAT_INIT */
#include "hi_io.h"              /* GPIO0 / GPIO1 引脚复用与上拉宏 */
#include "hi_gpio.h"            /* hi_gpio_init / hi_gpio_set_dir */
#include "hi_uart.h"            /* hi_uart_init / hi_uart_read / hi_uart_write / hi_uart_deinit */
#include "hi_time.h"            /* hi_get_milli_seconds 获取开机毫秒时间戳 */
#endif

/* ==================== 1. AT6010 HCI 协议与避障滤波参数宏 ==================== */
#define MS60_REPLY_HEAD             0x59U   /* 命令回复帧头 0x59 (HCI V1.4 第 2.2 节: 59 CMD LEN PAYLOAD CHK_LO CHK_HI) */
#define MS60_ACTIVE_HEAD            0x5AU   /* 主动上报帧头 0x5A (HCI V1.4 第 3.4 节: 5A LEN PAYLOAD CHK8) */
#define MS60_CMD_GET_DET_INFO       0x30U   /* 3.2.6 获取雷达毫米级感应信息命令码 (回复 20B fmcw_det_info_t) */

#define MS60_MAX_PAYLOAD_LEN        64U     /* 允许接收的最大载荷字节数，防非法长度越界 */
#define MS60_RX_BUF_SIZE            72U     /* 帧缓存容量 (>= 3B头 + 64B载荷 + 2B校验 = 69B) */
#define MS60_DRAIN_LIMIT_BYTES      512U    /* 单次调用最多吸干的 UART1 字节数，防死循环 */

#define MS60_POLL_INTERVAL_MS       60U     /* 主动发送 58 30 00 88 00 的查询周期 (60ms ≈ 16.7Hz) */
#define MS60_MIN_VALID_DIST_CM      25U     /* 近距盲区下限 (cm)：屏蔽手/衣领/盲杖支架等超近距自反射噪点 */
#define MS60_MAX_VALID_DIST_CM      500U    /* 契约 02 有效测距上限 (cm)，超过则统一上报 999 */
#define MS60_FRONT_SECTOR_DEG       22      /* 正前方扇区半角 (度)：收窄至 ±22° 专注正前方通道，滤除侧向桌椅/墙壁回波 */
#define MS60_NO_TARGET_TIMEOUT_MS   500U    /* 超过 500ms 未见确认目标则清空窗口恢复 d=999, st=0 */
#define MS60_MIN_RB_CONF            15U     /* 距离置信度门槛 (0~16)：实测真目标为 16，抬高至 15 滤除弱多径鬼影 */
#define MS60_MIN_ANGLE_CONF         12U     /* 角度置信度门槛 (0~16)：低于 12 的不可靠角度帧直接丢弃，防侧向鬼影混入 */

/* 多级去噪与稳态防抖参数（消除多目标/多径跳点导致的 Qt 大屏满屏红点） */
#define MS60_CONFIRM_FRAMES         3U      /* 连续确认帧数：新目标或跳变目标须连续稳定 3 帧 (~180ms) 才确认上屏 */
#define MS60_MAX_JUMP_DIST_CM       35U     /* 帧间最大连续距离跳变门限 (cm)：超限判为跳点/切目标，进入候选确认 */
#define MS60_MAX_JUMP_ANG_DEG       15      /* 帧间最大连续角度跳变门限 (deg)：超限判为跳点/切目标，进入候选确认 */
#define MS60_DEADBAND_DIST_CM       8U      /* 距离输出死区 (cm)：静止障碍微抖 < 8cm 锁住输出，防地图连环刷红点 */
#define MS60_DEADBAND_ANG_DEG       4       /* 角度输出死区 (deg)：静止障碍微抖 < 4° 锁住输出 */
#define MS60_EMA_PREV_WEIGHT        7U      /* 轻度一阶平滑旧值权重 (0.7) */
#define MS60_EMA_NEW_WEIGHT         3U      /* 轻度一阶平滑新值权重 (0.3) */
#define MS60_INVERT_ANGLE_SIGN      0       /* 角度符号校正：若实测右移角度为负，将此宏改为 1 对齐契约“右正左负” */

/* 兼容保留：AT6010 0x5A 主动上报 PAYLOAD[0] 的 TYPE 枚举 */
#define MS60_TYPE_FULL_INFO         0x00U
#define MS60_TYPE_MOT_EXIST         0x03U
#define MS60_TYPE_REGION            0x05U
#define MS60_TYPE_BSD               0x07U

/* ==================== 2. 模块私有持久化状态 ==================== */
static bool s_uart1_inited = false;                     /* 标记 UART1 是否已完成初始化 */
static uint8_t s_frame_buf[MS60_RX_BUF_SIZE];           /* 当前正在拼装的单帧缓存（自动兼容 0x59 与 0x5A） */
static uint8_t s_frame_idx = 0U;                        /* 当前帧缓存已写入的字节数 */
static uint16_t s_dist_win[5] = {                       /* 5 点滑动中值滤波环形窗口，初始全填无目标 999 */
    PATHGUARD_RADAR_NO_TARGET_CM,
    PATHGUARD_RADAR_NO_TARGET_CM,
    PATHGUARD_RADAR_NO_TARGET_CM,
    PATHGUARD_RADAR_NO_TARGET_CM,
    PATHGUARD_RADAR_NO_TARGET_CM
};
static int16_t s_ang_win[5] = {0, 0, 0, 0, 0};          /* 5 点滑动中值滤波水平角度窗口 (单位: deg) */
static uint8_t s_win_pos = 0U;                          /* 环形窗口下一个写入槽位 (0~4) */
static int16_t s_filtered_angle_deg = 0;                /* 同步输出给上位机的滤波后障碍物水平角度 (无目标为 0) */
static uint8_t s_latest_state = 0U;                     /* 最近一次检出障碍物的状态码 (1=运动, 2=静止/微动) */
static uint32_t s_last_target_ms = 0U;                  /* 最近一次收到确认障碍物帧的系统毫秒时刻 */
static bool s_has_target = false;                       /* 当前是否处于“存在已确认目标”状态 */
static uint32_t s_last_poll_ms = 0U;                    /* 上次发送 58 30 00 88 00 主动查询指令的时刻 */

/* 主跟踪器 + 候选挑战者状态（防多径跳点与 A/B 物件间乒乓来回跳） */
static uint16_t s_track_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM; /* 当前已锁定主目标的参考距离 (cm) */
static int16_t s_track_angle_deg = 0;                   /* 当前已锁定主目标的参考角度 (deg) */
static uint16_t s_cand_d_hist[MS60_CONFIRM_FRAMES];     /* 候选目标最近 N 帧距离历史 */
static int16_t s_cand_a_hist[MS60_CONFIRM_FRAMES];      /* 候选目标最近 N 帧角度历史 */
static uint8_t s_cand_streak = 0U;                      /* 候选目标已连续一致的帧数 (0 ~ MS60_CONFIRM_FRAMES) */

/* 输出端死区锁定 + 轻度 EMA 平滑状态（仅在有新雷达帧更新窗口时推进，避免 50Hz 主循环重复平滑） */
static bool s_filter_dirty = false;                     /* 标记滤波窗口自上次读出后是否收到新帧 */
static bool s_out_valid = false;                        /* 当前输出锁存器是否处于有效目标态 */
static uint16_t s_out_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM; /* 经死区锁定+EMA平滑后的输出距离 (cm) */
static int16_t s_out_angle_deg = 0;                     /* 经死区锁定+EMA平滑后的输出角度 (deg) */

/* 串口诊断统计（供 cane_main_app.c 在 UartAssist 打印，绝不影响契约 JSON） */
static uint32_t s_rx_bytes_total = 0U;                  /* UART1 累计接收原始字节数 */
static uint32_t s_ok_frames = 0U;                       /* 校验通过的合法雷达数据帧数 */
static uint32_t s_bad_crc = 0U;                         /* 校验失败次数 */
static uint8_t s_last_type = 0xFFU;                     /* 最近一帧类型（0x30 表示 59 30 毫米级查询回复） */
static uint16_t s_last_raw_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM; /* 最近原始距离 (cm) */
static int16_t s_last_raw_angle = 0;                    /* 最近原始水平角度 (deg) */
static uint32_t s_last_raw_dump_ms = 0U;                /* 上次原始 HEX 诊断打印时刻 */

#ifdef PATHGUARD_HOST_TEST
static uint32_t s_host_now_ms = 0U;                     /* 宿主机单元测试用的可控模拟时间戳 */
#endif

/* ==================== 3. 小端解包、校验与滤波辅助函数 ==================== */

/* 将小端 2 字节拼装为无符号 16 位整数 */
static inline uint16_t ms60_le_u16(uint8_t lo, uint8_t hi) {
    return (uint16_t)(((uint16_t)hi << 8) | (uint16_t)lo);
}

/* 将小端 2 字节拼装为有符号 16 位整数 */
static inline int16_t ms60_le_i16(uint8_t lo, uint8_t hi) {
    return (int16_t)ms60_le_u16(lo, hi);
}

/* 取有符号整型绝对值 */
static inline int ms60_abs_int(int v) {
    return (v < 0) ? -v : v;
}

/* 获取当前系统毫秒时间戳 */
static uint32_t ms60_now_ms(void) {
#ifndef PATHGUARD_HOST_TEST
    return (uint32_t)hi_get_milli_seconds();
#else
    return s_host_now_ms;
#endif
}

/* 计算缓冲区间 [buf[0]..buf[len-1]] 的 16 位无符号累加和（用于 0x59 回复帧校验） */
static uint16_t ms60_checksum16(const uint8_t *buf, uint8_t len) {
    uint16_t sum = 0U;                                  /* 16 位累加器 */
    for (uint8_t i = 0U; i < len; ++i) {
        sum = (uint16_t)(sum + (uint16_t)buf[i]);       /* 逐字节累加 */
    }
    return sum;
}

/* 有符号 16 位 5 点中值滤波辅助（用于对水平角度去毛刺飞点） */
static int16_t ms60_median_filter_i16_5(int16_t w0, int16_t w1, int16_t w2, int16_t w3, int16_t w4) {
    int16_t a[5] = {w0, w1, w2, w3, w4};
    for (int i = 0; i < 4; ++i) {
        for (int j = i + 1; j < 5; ++j) {
            if (a[i] > a[j]) {
                const int16_t t = a[i];
                a[i] = a[j];
                a[j] = t;
            }
        }
    }
    return a[2];
}

/* 3 点中值辅助（无符号 16 位距离） */
static uint16_t ms60_median_u16_3(uint16_t a, uint16_t b, uint16_t c) {
    if (a > b) { const uint16_t t = a; a = b; b = t; }
    if (b > c) { const uint16_t t = b; b = c; c = t; }
    if (a > b) { const uint16_t t = a; a = b; b = t; }
    return b;
}

/* 3 点中值辅助（有符号 16 位角度） */
static int16_t ms60_median_i16_3(int16_t a, int16_t b, int16_t c) {
    if (a > b) { const int16_t t = a; a = b; b = t; }
    if (b > c) { const int16_t t = b; b = c; c = t; }
    if (a > b) { const int16_t t = a; a = b; b = t; }
    return b;
}

/* 纯整数对称四舍五入 EMA：out = (7 * prev + 3 * curr) / 10 */
static uint16_t ms60_ema_u16(uint16_t prev, uint16_t curr) {
    const uint32_t num = (uint32_t)MS60_EMA_PREV_WEIGHT * (uint32_t)prev +
                         (uint32_t)MS60_EMA_NEW_WEIGHT * (uint32_t)curr + 5U;
    return (uint16_t)(num / 10U);
}

static int16_t ms60_ema_i16(int16_t prev, int16_t curr) {
    const int32_t num = (int32_t)MS60_EMA_PREV_WEIGHT * (int32_t)prev +
                        (int32_t)MS60_EMA_NEW_WEIGHT * (int32_t)curr;
    const int32_t adj = (num >= 0) ? 5 : -5;
    return (int16_t)((num + adj) / 10);
}

/* 判断两帧目标是否在连续跳变门限内（|Δd| <= 35cm 且 |Δang| <= 15°） */
static bool ms60_is_continuous(uint16_t d1, int16_t a1, uint16_t d2, int16_t a2) {
    const int dd = ms60_abs_int((int)d1 - (int)d2);
    const int da = ms60_abs_int((int)a1 - (int)a2);
    return (dd <= (int)MS60_MAX_JUMP_DIST_CM) && (da <= MS60_MAX_JUMP_ANG_DEG);
}

/* 清空候选挑战者状态 */
static void ms60_reset_candidate(void) {
    s_cand_streak = 0U;
    for (uint8_t i = 0U; i < MS60_CONFIRM_FRAMES; ++i) {
        s_cand_d_hist[i] = PATHGUARD_RADAR_NO_TARGET_CM;
        s_cand_a_hist[i] = 0;
    }
}

/* 清空 5 点距离/角度滤波窗口为“无目标 (999 / 0°)”并重置全部跟踪与输出锁存状态 */
static void ms60_reset_filter_window(void) {
    for (uint8_t i = 0U; i < 5U; ++i) {
        s_dist_win[i] = PATHGUARD_RADAR_NO_TARGET_CM;   /* 逐槽填回无目标占位值 999 */
        s_ang_win[i] = 0;                               /* 角度窗口同步归 0° */
    }
    s_win_pos = 0U;                                     /* 写入指针归零 */
    s_latest_state = 0U;                                /* 状态码归 0 */
    s_filtered_angle_deg = 0;                           /* 输出角度归 0° */
    s_has_target = false;                               /* 清除已确认目标标志 */
    s_track_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
    s_track_angle_deg = 0;
    ms60_reset_candidate();
    s_out_valid = false;
    s_out_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
    s_out_angle_deg = 0;
    s_filter_dirty = true;
}

/* 将一帧有效原始测距与水平角度经过“主跟踪连续性 + 3 帧候选确认”门控后压入 5 点滑动窗口 */
static void ms60_push_sample(uint16_t raw_dist_cm, int16_t raw_angle_deg,
                             uint8_t raw_state, uint32_t now_ms) {
    /* 1. 无目标或超出 [25cm, 500cm] 有效量程：清空候选并向窗口滚入 999 / 0° */
    if (raw_state == 0U ||
        raw_dist_cm < MS60_MIN_VALID_DIST_CM ||
        raw_dist_cm > MS60_MAX_VALID_DIST_CM) {
        ms60_reset_candidate();
        if (s_has_target) {
            s_dist_win[s_win_pos] = PATHGUARD_RADAR_NO_TARGET_CM;
            s_ang_win[s_win_pos] = 0;
            s_win_pos = (uint8_t)((s_win_pos + 1U) % 5U);
            s_filter_dirty = true;
        }
        return;
    }

    /* 2. 若已锁定主目标且本帧在连续门限内：直接稳定跟踪，清空任何偶发跳变挑战者 */
    if (s_has_target &&
        ms60_is_continuous(raw_dist_cm, raw_angle_deg, s_track_dist_cm, s_track_angle_deg)) {
        ms60_reset_candidate();
        s_dist_win[s_win_pos] = raw_dist_cm;
        s_ang_win[s_win_pos] = raw_angle_deg;
        s_win_pos = (uint8_t)((s_win_pos + 1U) % 5U);
        s_track_dist_cm = raw_dist_cm;
        s_track_angle_deg = raw_angle_deg;
        s_latest_state = raw_state;
        s_last_target_ms = now_ms;
        s_filter_dirty = true;
        return;
    }

    /* 3. 新目标出现或大幅跳变：进入候选挑战者连续确认（必须连续 3 帧一致，拦截单帧飞点与多径乒乓） */
    if (s_cand_streak == 0U ||
        !ms60_is_continuous(raw_dist_cm, raw_angle_deg,
                            s_cand_d_hist[s_cand_streak - 1U],
                            s_cand_a_hist[s_cand_streak - 1U])) {
        s_cand_d_hist[0] = raw_dist_cm;
        s_cand_a_hist[0] = raw_angle_deg;
        s_cand_streak = 1U;
        return;
    }

    s_cand_d_hist[s_cand_streak] = raw_dist_cm;
    s_cand_a_hist[s_cand_streak] = raw_angle_deg;
    s_cand_streak++;

    if (s_cand_streak < MS60_CONFIRM_FRAMES) {
        return;                                         /* 未满 3 帧连续稳定，绝不污染输出窗口 */
    }

    /* 4. 候选连续稳定满 3 帧：晋升为主目标，用 3 帧实测历史 + 3 帧中值填满 5 槽窗口实现干净切换 */
    const uint16_t seed_d = ms60_median_u16_3(s_cand_d_hist[0], s_cand_d_hist[1], s_cand_d_hist[2]);
    const int16_t seed_a = ms60_median_i16_3(s_cand_a_hist[0], s_cand_a_hist[1], s_cand_a_hist[2]);
    s_dist_win[0] = s_cand_d_hist[0]; s_ang_win[0] = s_cand_a_hist[0];
    s_dist_win[1] = s_cand_d_hist[1]; s_ang_win[1] = s_cand_a_hist[1];
    s_dist_win[2] = s_cand_d_hist[2]; s_ang_win[2] = s_cand_a_hist[2];
    s_dist_win[3] = seed_d;           s_ang_win[3] = seed_a;
    s_dist_win[4] = seed_d;           s_ang_win[4] = seed_a;
    s_win_pos = 3U;

    s_track_dist_cm = raw_dist_cm;
    s_track_angle_deg = raw_angle_deg;
    s_latest_state = raw_state;
    s_last_target_ms = now_ms;
    s_has_target = true;
    s_out_valid = false;                                /* 切换新目标直接对齐 3 帧中值，防旧/新目标插值出虚空中间红点 */
    s_filter_dirty = true;
    ms60_reset_candidate();
}

/* ==================== 4. 毫米级 0x30 结构体解析与 0x5A 兼容解析 ==================== */

/* 解析 20 字节 fmcw_det_info_t（同时服务于 0x59 0x30 主动查询回复与 0x5A TYPE=0 主动上报） */
static void ms60_handle_fmcw_det_info(const uint8_t *info20, uint32_t now_ms) {
    /* 严格对照 HCI V1.4 第 3.2.6 / 3.4.1 节 fmcw_det_info_t (20B) 字节偏移：
     * [0]=is_detected, [1]=det_result, [2..3]=u16 range_mm, [4..5]=s16 angle_deg,
     * [6..7]=s16 velo, [8..13]=reserved[6], [14]=rb_conf(0~16), [15]=angle_conf(0~16), [16..19]=frame_idx */
    const uint8_t is_detected = info20[0];              /* 综合检出标志 (1=检出, 0=无人/无障碍) */
    const uint8_t det_result = info20[1];               /* 0x01靠近/0x02远离/0x04运动/0x08微动/0x10呼吸 */
    const uint16_t range_mm = ms60_le_u16(info20[2], info20[3]); /* 毫米级原始距离 (mm) */
    int16_t angle_deg = ms60_le_i16(info20[4], info20[5]);       /* 水平角度 (1°) */
#if MS60_INVERT_ANGLE_SIGN
    angle_deg = (int16_t)(-angle_deg);
#endif
    const uint8_t rb_conf = info20[14];                 /* 距离置信度 (0~16) */
    const uint8_t angle_conf = info20[15];              /* 角度置信度 (0~16) */

    if (is_detected == 0U) {                            /* 雷达明确报告当前无目标 */
        s_last_raw_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
        s_last_raw_angle = 0;
        ms60_push_sample(PATHGUARD_RADAR_NO_TARGET_CM, 0, 0U, now_ms);
        return;
    }

    const uint16_t dist_cm = (uint16_t)((range_mm + 5U) / 10U); /* 毫米四舍五入转换为厘米 */
    s_last_raw_dist_cm = dist_cm;                       /* 保存原始距离供诊断打印 */
    s_last_raw_angle = angle_deg;                       /* 保存原始角度供诊断打印 */

    /* 低距离/低角度置信度帧直接丢弃，防止多径鬼影绕过扇区过滤污染窗口 */
    if (rb_conf < MS60_MIN_RB_CONF || angle_conf < MS60_MIN_ANGLE_CONF) {
        if (!s_has_target) {
            ms60_reset_candidate();
        }
        return;
    }

    /* 近距盲区 (<25cm) 或超出 ±22° 正前方扇区：按无正前方有效障碍处理 */
    if (dist_cm < MS60_MIN_VALID_DIST_CM ||
        dist_cm > MS60_MAX_VALID_DIST_CM ||
        ms60_abs_int((int)angle_deg) > MS60_FRONT_SECTOR_DEG) {
        ms60_push_sample(PATHGUARD_RADAR_NO_TARGET_CM, 0, 0U, now_ms);
        return;
    }

    /* 靠近(0x01)/远离(0x02)/运动(0x04) 归类为 1(运动/突发)；微动(0x08)/呼吸(0x10) 归类为 2(静止/微动) */
    const uint8_t state = ((det_result & 0x07U) != 0U) ? 1U : 2U;
    ms60_push_sample(dist_cm, angle_deg, state, now_ms);
}

/* 解析校验通过的 0x59 回复帧 (frame[0]=0x59, frame[1]=CMD, frame[2]=LEN, frame[3..]=PARA) */
static void ms60_handle_reply_frame(uint8_t cmd, const uint8_t *para, uint8_t para_len, uint32_t now_ms) {
    if (cmd == MS60_CMD_GET_DET_INFO && para_len >= 20U) {
        s_ok_frames++;                                  /* 累计合法 0x30 测距回复帧数 */
        s_last_type = MS60_CMD_GET_DET_INFO;            /* 诊断类型记为 0x30 (48) */
        ms60_handle_fmcw_det_info(para, now_ms);        /* 解包 20 字节毫米级探测信息 */
    }
}

/* 兼容解析校验通过的 0x5A 主动上报 PAYLOAD（供刷了 BSD/ULP 固件的雷达使用） */
static void ms60_handle_active_payload(const uint8_t *payload, uint8_t payload_len, uint32_t now_ms) {
    const uint8_t type = payload[0];
    s_ok_frames++;
    s_last_type = type;

    if (type == MS60_TYPE_FULL_INFO && payload_len >= 21U) {
        ms60_handle_fmcw_det_info(&payload[1], now_ms); /* 复用 20B fmcw_det_info_t 解包逻辑 */
        return;
    }

    if (type == MS60_TYPE_BSD && payload_len >= 5U) {
        uint16_t obj_num = ms60_le_u16(payload[1], payload[2]);
        if (obj_num > 8U) {
            obj_num = 8U;
        }
        if ((uint16_t)payload_len < (uint16_t)(5U + obj_num * 4U)) {
            return;
        }
        uint16_t best_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
        int16_t best_angle = 0;
        uint8_t best_state = 0U;
        for (uint16_t i = 0U; i < obj_num; ++i) {
            const uint8_t *obj = &payload[5U + i * 4U];
            const int8_t range_m = (int8_t)obj[0];
            const int8_t angle_deg = (int8_t)obj[1];
            const int8_t velo_m_s = (int8_t)obj[2];
            if (range_m < 0 || (range_m == 0 && velo_m_s == 0)) {
                continue;
            }
            const uint16_t dist_cm = (range_m == 0) ? 50U : (uint16_t)((uint16_t)range_m * 100U);
            s_last_raw_dist_cm = dist_cm;
            s_last_raw_angle = (int16_t)angle_deg;
            if (ms60_abs_int((int)angle_deg) > MS60_FRONT_SECTOR_DEG) {
                continue;
            }
            if (dist_cm <= MS60_MAX_VALID_DIST_CM && dist_cm < best_dist_cm) {
                best_dist_cm = dist_cm;
                best_angle = (int16_t)angle_deg;
                best_state = (velo_m_s != 0) ? 1U : 2U;
            }
        }
        ms60_push_sample(best_dist_cm, best_angle, best_state, now_ms);
        return;
    }

    if (type == MS60_TYPE_MOT_EXIST && payload_len >= 9U) {
        const uint8_t is_detected = payload[1];
        const uint8_t det_result = payload[2];
        const uint16_t range_mm = ms60_le_u16(payload[3], payload[4]);
        const int16_t angle_deg = ms60_le_i16(payload[5], payload[6]);
        s_last_raw_dist_cm = (uint16_t)((range_mm + 5U) / 10U);
        s_last_raw_angle = angle_deg;
        if (is_detected == 0U || ms60_abs_int((int)angle_deg) > MS60_FRONT_SECTOR_DEG) {
            ms60_push_sample(PATHGUARD_RADAR_NO_TARGET_CM, 0, 0U, now_ms);
            return;
        }
        ms60_push_sample(s_last_raw_dist_cm, angle_deg, ((det_result & 0x07U) != 0U) ? 1U : 2U, now_ms);
        return;
    }

    if (type == MS60_TYPE_REGION && payload_len >= 17U) {
        uint16_t obj_num = ms60_le_u16(payload[1], payload[2]);
        if (obj_num > 3U) {
            obj_num = 3U;
        }
        uint16_t best_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
        int16_t best_angle = 0;
        uint8_t best_state = 0U;
        for (uint16_t i = 0U; i < obj_num; ++i) {
            const uint8_t *obj = &payload[5U + i * 4U];
            const uint16_t range_mm = ms60_le_u16(obj[0], obj[1]);
            const int16_t angle_deg = ms60_le_i16(obj[2], obj[3]);
            if (range_mm == 0U || ms60_abs_int((int)angle_deg) > MS60_FRONT_SECTOR_DEG) {
                continue;
            }
            const uint16_t dist_cm = (uint16_t)((range_mm + 5U) / 10U);
            if (dist_cm <= MS60_MAX_VALID_DIST_CM && dist_cm < best_dist_cm) {
                best_dist_cm = dist_cm;
                best_angle = angle_deg;
                best_state = 1U;
            }
        }
        ms60_push_sample(best_dist_cm, best_angle, best_state, now_ms);
    }
}

/* ==================== 5. 双帧头 (0x59 回复帧 + 0x5A 主动帧) 安全字节流状态机 ==================== */

/* 根据帧头与长度字段判定一个候选帧是否合法，合法时输出整帧总字节数 */
static bool ms60_probe_frame_total_len(const uint8_t *buf, uint8_t avail, uint8_t *out_total) {
    if (avail == 0U) {
        return false;
    }
    if (buf[0] == MS60_REPLY_HEAD) {                    /* 0x59 回复帧: [0]=59 [1]=CMD [2]=LEN [3..]=PARA [..+2]=CHK16 */
        if (avail < 3U) {
            return false;                               /* 尚未收齐 LEN 字节 */
        }
        const uint8_t para_len = buf[2];
        if (para_len > MS60_MAX_PAYLOAD_LEN) {
            return false;                               /* 长度超限，判定假帧头 */
        }
        *out_total = (uint8_t)(para_len + 5U);          /* 1B头 + 1B命令 + 1B长 + LEN + 2B校验 */
        return true;
    }
    if (buf[0] == MS60_ACTIVE_HEAD) {                   /* 0x5A 主动帧: [0]=5A [1]=LEN [2..]=PAYLOAD [..+1]=CHK8 */
        if (avail < 2U) {
            return false;
        }
        const uint8_t pay_len = buf[1];
        if (pay_len == 0U || pay_len > MS60_MAX_PAYLOAD_LEN) {
            return false;
        }
        *out_total = (uint8_t)(pay_len + 3U);           /* 1B头 + 1B长 + LEN + 1B校验 */
        return true;
    }
    return false;
}

/* 校验一个已收齐的候选帧，通过则分发解包并返回 true */
static bool ms60_verify_and_dispatch(const uint8_t *buf, uint8_t total_len, uint32_t now_ms) {
    if (buf[0] == MS60_REPLY_HEAD) {
        const uint16_t calc = ms60_checksum16(buf, (uint8_t)(total_len - 2U));
        const uint16_t recv = ms60_le_u16(buf[total_len - 2U], buf[total_len - 1U]);
        if (calc != recv) {
            return false;                               /* 16 位小端校验和不匹配 */
        }
        ms60_handle_reply_frame(buf[1], &buf[3], buf[2], now_ms);
        return true;
    }
    if (buf[0] == MS60_ACTIVE_HEAD) {
        const uint8_t calc8 = (uint8_t)(ms60_checksum16(buf, (uint8_t)(total_len - 1U)) & 0xFFU);
        if (calc8 != buf[total_len - 1U]) {
            return false;                               /* 8 位校验和不匹配 */
        }
        ms60_handle_active_payload(&buf[2], buf[1], now_ms);
        return true;
    }
    return false;
}

/* 校验失败时的非递归安全滑动重同步：在 [1..total_len-1] 中查找下一个有效 0x59 / 0x5A 帧 */
static void ms60_resync_buffer(uint8_t total_len, uint32_t now_ms) {
    uint8_t i = 1U;
    while (i < total_len) {
        const uint8_t h = s_frame_buf[i];
        if (h != MS60_REPLY_HEAD && h != MS60_ACTIVE_HEAD) {
            ++i;
            continue;
        }
        const uint8_t remain = (uint8_t)(total_len - i);
        const uint8_t min_hdr = (h == MS60_REPLY_HEAD) ? 3U : 2U;
        if (remain < min_hdr) {                         /* 长度字节还没到齐，先保留头部等后续字节 */
            memmove(&s_frame_buf[0], &s_frame_buf[i], remain);
            s_frame_idx = remain;
            return;
        }
        uint8_t cand_total = 0U;
        if (!ms60_probe_frame_total_len(&s_frame_buf[i], remain, &cand_total)) {
            ++i;                                        /* 候选 LEN 非法，跳过 */
            continue;
        }
        if (remain < cand_total) {                      /* 合法候选帧尚未收完，搬移至帧头继续拼装 */
            memmove(&s_frame_buf[0], &s_frame_buf[i], remain);
            s_frame_idx = remain;
            return;
        }
        if (ms60_verify_and_dispatch(&s_frame_buf[i], cand_total, now_ms)) {
            i = (uint8_t)(i + cand_total);              /* 嵌套合法帧解包成功，继续检查剩余尾部 */
        } else {
            ++i;                                        /* 校验未通过，滑动 1 字节继续找 */
        }
    }
    s_frame_idx = 0U;                                   /* 无剩余有效候选，清空缓存 */
}

/* 逐字节喂入双帧头状态机（自动识别 0x59 回复帧与 0x5A 主动帧） */
static void ms60_parse_byte(uint8_t byte, uint32_t now_ms) {
    /* 阶段 0：等待合法帧头 0x59 或 0x5A */
    if (s_frame_idx == 0U) {
        if (byte == MS60_REPLY_HEAD || byte == MS60_ACTIVE_HEAD) {
            s_frame_buf[0] = byte;
            s_frame_idx = 1U;
        }
        return;
    }

    /* 防御性越界保护 */
    if (s_frame_idx >= MS60_RX_BUF_SIZE) {
        s_frame_idx = 0U;
        if (byte == MS60_REPLY_HEAD || byte == MS60_ACTIVE_HEAD) {
            s_frame_buf[0] = byte;
            s_frame_idx = 1U;
        }
        return;
    }

    s_frame_buf[s_frame_idx++] = byte;                  /* 追加当前字节 */

    /* 校验 LEN 字段合法性并确定整帧期望总长 */
    const uint8_t min_hdr = (s_frame_buf[0] == MS60_REPLY_HEAD) ? 3U : 2U;
    if (s_frame_idx < min_hdr) {
        return;                                         /* 尚未收到 LEN 字节，继续等待 */
    }
    uint8_t total_len = 0U;
    if (!ms60_probe_frame_total_len(s_frame_buf, s_frame_idx, &total_len)) {
        ms60_resync_buffer(s_frame_idx, now_ms);        /* LEN 非法，立即在已收字节内重同步 */
        return;
    }
    if (s_frame_idx < total_len) {
        return;                                         /* 整帧尚未收齐，继续等待下一字节 */
    }

    /* 收齐整帧：校验并分发 */
    if (!ms60_verify_and_dispatch(s_frame_buf, total_len, now_ms)) {
        s_bad_crc++;                                    /* 记录校验失败次数 */
        ms60_resync_buffer(total_len, now_ms);          /* 滑动重同步防漏真帧 */
        return;
    }
    s_frame_idx = 0U;                                   /* 解包成功，清空缓存准备接收下一帧 */
}

/* ==================== 6. 冻结对外接口实现 ==================== */

#ifndef PATHGUARD_HOST_TEST
/* 配置 Hi3861 GPIO0(UART1_TXD) 与 GPIO1(UART1_RXD) 复用与上拉 */
static int ms60_uart1_gpio_init(void) {
    const hi_u32 ret = hi_gpio_init();
    if (ret != HI_ERR_SUCCESS && ret != HI_ERR_GPIO_REPEAT_INIT) {
        return -1;
    }
    /* GPIO0 -> UART1 TX (接雷达绿线 P7/RX) */
    if (hi_io_set_pull(HI_IO_NAME_GPIO_0, HI_IO_PULL_UP) != HI_ERR_SUCCESS ||
        hi_io_set_func(HI_IO_NAME_GPIO_0, HI_IO_FUNC_GPIO_0_UART1_TXD) != HI_ERR_SUCCESS ||
        hi_gpio_set_dir(HI_GPIO_IDX_0, HI_GPIO_DIR_OUT) != HI_ERR_SUCCESS) {
        return -1;
    }
    /* GPIO1 -> UART1 RX (接雷达蓝线 P8/TX)，启用上拉防未插雷达时浮空乱码 */
    if (hi_io_set_pull(HI_IO_NAME_GPIO_1, HI_IO_PULL_UP) != HI_ERR_SUCCESS ||
        hi_io_set_func(HI_IO_NAME_GPIO_1, HI_IO_FUNC_GPIO_1_UART1_RXD) != HI_ERR_SUCCESS ||
        hi_gpio_set_dir(HI_GPIO_IDX_1, HI_GPIO_DIR_IN) != HI_ERR_SUCCESS) {
        return -1;
    }
    return 0;
}
#endif

/* 初始化 UART1（实测波特率 115200）并复位内部滤波与诊断状态 */
int ms60_uart1_init(uint32_t baudrate) {
    if (baudrate == 0U) {
        return -1;
    }
    s_frame_idx = 0U;
    ms60_reset_filter_window();
    s_last_poll_ms = 0U;
    s_rx_bytes_total = 0U;
    s_ok_frames = 0U;
    s_bad_crc = 0U;
    s_last_type = 0xFFU;
    s_last_raw_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
    s_last_raw_angle = 0;
    s_last_raw_dump_ms = 0U;

#ifndef PATHGUARD_HOST_TEST
    if (ms60_uart1_gpio_init() != 0) {
        return -1;
    }
    if (s_uart1_inited) {
        (void)hi_uart_deinit(HI_UART_IDX_1);
        s_uart1_inited = false;
    }

    hi_uart_attribute attr = {0};
    attr.baud_rate = baudrate;                          /* 实板验证为 115200bps, 8N1 */
    attr.data_bits = HI_UART_DATA_BIT_8;
    attr.stop_bits = HI_UART_STOP_BIT_1;
    attr.parity = HI_UART_PARITY_NONE;

    hi_uart_extra_attr extra = {0};
    extra.rx_block = HI_UART_BLOCK_STATE_NONE_BLOCK;    /* 非阻塞读，绝不卡死 50Hz 主循环 */
    extra.tx_block = HI_UART_BLOCK_STATE_BLOCK;
    extra.rx_buf_size = 512;
    extra.tx_buf_size = 128;
    extra.rx_fifo_line = HI_FIFO_LINE_ONE_EIGHT;
    extra.rx_use_dma = HI_UART_NONE_DMA;
    extra.tx_use_dma = HI_UART_NONE_DMA;

    if (hi_uart_init(HI_UART_IDX_1, &attr, &extra) != HI_ERR_SUCCESS) {
        return -1;
    }
#endif

    s_uart1_inited = true;
    return 0;
}

/* 定时发送 0x30 毫米级查询 + 吸干 UART1 回复 + 5 点滑动中值滤波 -> 按契约 02 输出最终距离与状态 */
bool ms60_radar_read_filtered(uint16_t *out_dist_cm, uint8_t *out_state) {
    if (out_dist_cm == NULL || out_state == NULL || !s_uart1_inited) {
        return false;
    }

    const uint32_t now_ms = ms60_now_ms();

#ifndef PATHGUARD_HOST_TEST
    /* 1. 先吸干 UART1 上一拍可能已经回到缓存的 25 字节 0x59 0x30 回复帧 */
    uint8_t rx_buf[64];
    uint32_t drained = 0U;
    while (drained < MS60_DRAIN_LIMIT_BYTES) {
        const hi_s32 n = hi_uart_read(HI_UART_IDX_1, rx_buf, (hi_u32)sizeof(rx_buf));
        if (n <= 0) {
            break;
        }
        drained += (uint32_t)n;
        s_rx_bytes_total += (uint32_t)n;
        if ((s_ok_frames == 0U) && (s_last_raw_dump_ms == 0U || (now_ms - s_last_raw_dump_ms) >= 2000U)) {
            s_last_raw_dump_ms = now_ms;
            const hi_s32 dump_n = (n > 16) ? 16 : n;
            printf("[MS60] UART1 raw(%dB):", (int)n);
            for (hi_s32 k = 0; k < dump_n; ++k) {
                printf(" %02X", (unsigned int)rx_buf[k]);
            }
            printf("\r\n");
        }
        for (hi_s32 i = 0; i < n; ++i) {
            ms60_parse_byte(rx_buf[i], now_ms);
        }
    }

    /* 2. 每 60ms (~16.7Hz) 发送一次 3.2.6 毫米级查询指令 `58 30 00 88 00` 触发下一帧回复 */
    if (s_last_poll_ms == 0U || (now_ms - s_last_poll_ms) >= MS60_POLL_INTERVAL_MS) {
        static const uint8_t cmd_query_0x30[5] = {0x58U, 0x30U, 0x00U, 0x88U, 0x00U};
        (void)hi_uart_write(HI_UART_IDX_1, cmd_query_0x30, (hi_u32)sizeof(cmd_query_0x30));
        s_last_poll_ms = now_ms;
    }
#endif

    /* 3. 超时归零保护：若超过 500ms 未收到有效目标则清空窗口恢复 d=999, st=0 */
    if (s_has_target && (now_ms - s_last_target_ms) > MS60_NO_TARGET_TIMEOUT_MS) {
        ms60_reset_filter_window();
    }

    /* 4. 5 点滑动中值滤波剔除单帧毛刺飞点 */
    const uint16_t med_cm = radar_median_filter_5(
        s_dist_win[0], s_dist_win[1], s_dist_win[2], s_dist_win[3], s_dist_win[4]);

    /* 5. 输出端死区锁定 + 轻度一阶平滑（仅在新雷达帧到达时推进，杜绝 50Hz 主循环重复衰减与微小抖动） */
    if (med_cm < MS60_MIN_VALID_DIST_CM || med_cm > MS60_MAX_VALID_DIST_CM) {
        if (s_has_target || s_out_valid) {
            ms60_reset_filter_window();
        }
        s_filter_dirty = false;
        *out_dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
        *out_state = 0U;
        s_filtered_angle_deg = 0;
    } else {
        const int16_t med_ang = ms60_median_filter_i16_5(
            s_ang_win[0], s_ang_win[1], s_ang_win[2], s_ang_win[3], s_ang_win[4]);
        if (!s_out_valid) {
            s_out_dist_cm = med_cm;
            s_out_angle_deg = med_ang;
            s_out_valid = true;
        } else if (s_filter_dirty) {
            const int dd = ms60_abs_int((int)med_cm - (int)s_out_dist_cm);
            const int da = ms60_abs_int((int)med_ang - (int)s_out_angle_deg);
            /* 距离微抖 < 8cm 且角度微抖 < 4° 时锁死输出旧值；超出死区再 0.7/0.3 平滑跟进 */
            if (dd >= (int)MS60_DEADBAND_DIST_CM || da >= MS60_DEADBAND_ANG_DEG) {
                s_out_dist_cm = ms60_ema_u16(s_out_dist_cm, med_cm);
                s_out_angle_deg = ms60_ema_i16(s_out_angle_deg, med_ang);
            }
        }
        s_filter_dirty = false;
        *out_dist_cm = s_out_dist_cm;
        *out_state = (s_latest_state == 0U) ? 1U : s_latest_state;
        s_filtered_angle_deg = s_out_angle_deg;
    }
    return true;
}

/* ==================== 7. 开机唤醒指令与诊断统计辅助 ==================== */

/* 开机发送 0xD1 打开雷达感应 + 0xFE 查版本号，确保雷达处于开启态 */
void ms60_radar_send_probe(void) {
#ifndef PATHGUARD_HOST_TEST
    if (!s_uart1_inited) {
        return;
    }
    static const uint8_t cmd_on[6]  = {0x58U, 0xD1U, 0x01U, 0x01U, 0x2BU, 0x01U};
    static const uint8_t cmd_ver[5] = {0x58U, 0xFEU, 0x00U, 0x56U, 0x01U};
    (void)hi_uart_write(HI_UART_IDX_1, cmd_on, (hi_u32)sizeof(cmd_on));
    (void)hi_uart_write(HI_UART_IDX_1, cmd_ver, (hi_u32)sizeof(cmd_ver));
#endif
}

/* 返回与当前滤波距离配套的障碍物水平角度 (单位: 度, 无目标时为 0, 供 UDP JSON 扩展字段 "ang" 上报给成员 3) */
int16_t ms60_radar_get_filtered_angle_deg(void) {
    return s_filtered_angle_deg;
}

/* 导出 UART1 诊断统计供串口日志打印 */
void ms60_radar_get_diag(uint32_t *out_rx_bytes, uint32_t *out_ok_frames,
                         uint32_t *out_bad_crc, uint8_t *out_last_type,
                         uint16_t *out_raw_dist_cm, int16_t *out_raw_angle) {
    if (out_rx_bytes != NULL)    *out_rx_bytes = s_rx_bytes_total;
    if (out_ok_frames != NULL)   *out_ok_frames = s_ok_frames;
    if (out_bad_crc != NULL)     *out_bad_crc = s_bad_crc;
    if (out_last_type != NULL)   *out_last_type = s_last_type;
    if (out_raw_dist_cm != NULL) *out_raw_dist_cm = s_last_raw_dist_cm;
    if (out_raw_angle != NULL)   *out_raw_angle = s_last_raw_angle;
}

#ifdef PATHGUARD_HOST_TEST
void ms60_host_test_inject(const uint8_t *bytes, size_t len, uint32_t now_ms) {
    s_host_now_ms = now_ms;
    for (size_t i = 0U; i < len; ++i) {
        ms60_parse_byte(bytes[i], now_ms);
    }
}
void ms60_host_test_set_time(uint32_t now_ms) {
    s_host_now_ms = now_ms;
}
#endif
