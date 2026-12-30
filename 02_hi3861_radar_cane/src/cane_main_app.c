/**
 * @file cane_main_app.c
 * @brief 成员 2 Hi3861 导盲杖主控入口：三线程协作架构（50Hz 传感器采集发包 + 后台 Wi-Fi 自动重连 + 独立低优 OLED 显示）
 * @note 硬件接线：
 *       - UART1 (GPIO0 TX -> 雷达 P7/RX, GPIO1 RX -> 雷达 P8/TX): MS60-1211S80M-BSD 60GHz 毫米波雷达
 *       - UART2 (GPIO11 TX -> JY61P RX, GPIO12 RX -> JY61P TX): 维特 JY61P 6 轴姿态传感器 (115200bps / 100Hz)
 *       - I2C0  (GPIO9 SCL, GPIO10 SDA): 普中 Hi3861 板载 0.96 寸 SSD1306 OLED 屏（由 SDK pz_oled_bsp 驱动）
 *       - PWM5  (GPIO14 -> 排针 BP):     普中板载无源蜂鸣器 BZ1（经 ULN2003D 驱动，硬件 PWM5 分级报警）
 * @note 严格遵循契约 02 (contracts/02_hi3861_udp_protocol.md)：
 *       50Hz (20ms) 精确节拍组包发送 JSON 到 UDP 8888；支持 JY61P 拔掉 1 秒自动降级 has_imu=0 与雷达未接默认 d=999, st=0
 */

#include "cane_protocol.h"      /* 契约 02 数据包结构 CaneUdpPacket 与 JSON 序列化 cane_packet_to_json */
#include "ms60_radar_driver.h"  /* 冻结 MS60 毫米波雷达 UART1 驱动与 5 点中值滤波接口 */
#include "jy61p_driver.h"       /* 冻结 JY61P UART2 驱动与 11 字节状态机解析接口 */
#include "wifi_udp_client.h"    /* 冻结 Wi-Fi STA + lwIP UDP 发送接口 */
#include "cane_alert_driver.h"  /* 新增：主板无源蜂鸣器 (GPIO14/PWM5) 分级报警接口 */
#include "gait_binary_model.h"  /* 新增：端侧 16 维浅层随机森林步态门控 + 抗晃动计步模型 */

/* 由 ms60_radar_driver.c 提供的诊断与握手探测辅助（保持冻结 ms60_radar_driver.h 零修改） */
extern void ms60_radar_send_probe(void);
extern int16_t ms60_radar_get_filtered_angle_deg(void);
extern void ms60_radar_get_diag(uint32_t *out_rx_bytes, uint32_t *out_ok_frames,
                                uint32_t *out_bad_crc, uint8_t *out_last_type,
                                uint16_t *out_raw_dist_cm, int16_t *out_raw_angle);

#include <stdbool.h>            /* 引入 bool / true / false */
#include <stdio.h>              /* 引入 printf / snprintf */
#include <string.h>             /* 引入 memset */

#include "ohos_init.h"          /* 提供 SYS_RUN 开机自启动宏 */
#include "cmsis_os2.h"          /* 提供 CMSIS-RTOS2 线程 (osThreadNew) 与互斥锁 (osMutexNew/Acquire/Release) */
#include "hi_uart.h"            /* 提供 hi_uart_read / hi_uart_write / HI_UART_IDX_2 */
#include "hi_time.h"            /* 提供 hi_get_milli_seconds() 获取开机毫秒时间戳 */
#include "hi_task.h"            /* 提供 hi_sleep(ms) 毫秒级任务休眠 */

/* ==================== 1. 系统运行参数与开关宏 ==================== */
#define JY61P_BAUDRATE              115200U         /* JY61P 当前波特率（已永久烧录为 115200bps / 100Hz） */
/*
 * MS60 雷达 UART1 波特率（2026-12-22 实板 UartAssist 抓包实测确认）：
 * - 雷达版本 sw_ver=v0.5.0, hw_ver=v1.1，实际波特率为 115200bps，支持 0x30 毫米级主动查询！
 */
#define MS60_BAUDRATE               115200U

#define CANE_MAIN_STACK_SIZE        8192U           /* 50Hz 主采集与发包线程栈大小（含浮点 snprintf 需留足余量） */
#define CANE_WIFI_STACK_SIZE        4096U           /* 后台 Wi-Fi 连接/重连守护线程栈大小 */
#define CANE_OLED_STACK_SIZE        3072U           /* 独立 OLED 显示线程栈大小（含浮点格式化） */

#define PRINT_INTERVAL_MS           200U            /* UART0 串口抽样打印间隔 (ms)，避免 50Hz 刷屏拖慢主循环 */
#define OLED_REFRESH_MS             300U            /* OLED 独立线程刷新周期 (ms)，约 3.3Hz 流畅不闪烁 */
#define IMU_TIMEOUT_MS              1000U           /* 双模超时降级门限 (ms)：1 秒无 JY61P 帧则回落 has_imu=0 */
#define WIFI_RETRY_INTERVAL_MS      5000U           /* Wi-Fi 未连接或断线后的自动重连间隔 (ms) */
#define WIFI_FAIL_RECONNECT_STREAK  100U            /* 连续 UDP 发送失败次数上限 (100 * 20ms = 2 秒) 触发自动重连 */

#define CANE_WIFI_SSID              "PathGuard_Net" /* 上位机或手机热点名称 */
#define CANE_WIFI_PASSWORD          "12345678"      /* 热点密码 */

#define CANE_ENABLE_OLED_SHOW       1               /* OLED 总开关：1=开启独立低优先级 OLED 刷新线程，0=完全关闭 */
#define CANE_OLED_SHOW_RADAR        1               /* OLED 分项开关：1=显示 MS60 雷达(距离/水平角度/报警)，0=不显示 */
#define CANE_OLED_SHOW_IMU          0                /* OLED 分项开关：1=显示 JY61P 姿态与加速度，0=不显示 */
#define CANE_ENABLE_BUZZER          0               /* 1=开启主板无源蜂鸣器三级报警 (GPIO14->BP), 0=关闭静音 */
#define CANE_CONFIG_JY61P_ONCE      0               /* 1=上电执行一次改 115200/100Hz 并写 Flash；已生效务必保持 0 */
#define CANE_ALERT_SELFTEST_MS      150U            /* 开机蜂鸣器自检时长 (ms)：上电“滴”一声确认 IO14->BP 接线正常，0=关闭 */
#define CANE_ENABLE_GAIT_MODEL      1               /* 1=开启 Hi3861 端侧随机森林步态门控与抗晃动计步, 0=关闭 */
#define CANE_GAIT_THRESHOLD         GAIT_DEFAULT_THRESHOLD /* 与 deploy_config.json / gait_binary_model.h 严格统一 */
#define CANE_ENABLE_YAW_STABILIZER  1               /* 1=开启开机自动归零(0.0°起步) + 静止ZUPT防漂移锁向 */
#define CANE_YAW_MOUNT_OFFSET_DEG   0.0f            /* 固定安装水平偏角补偿 (deg, 顺时针偏填正/逆时针偏填负, 正装填 0.0f) */
#define CANE_YAW_INVERT_SIGN        0               /* 1=若左转时地图向右转则翻转 yaw/gz 符号, 0=正常正装(左正右负) */

/* ==================== 2. 板载 OLED 驱动声明与跨线程共享状态 ==================== */
#if CANE_ENABLE_OLED_SHOW
/* 以下 4 个函数由 SDK applications/sample/wifi-iot/app/BUILD.gn 已链接的 pz_oled_bsp 提供 */
extern void oled_init(void);
extern void oled_clear(void);
extern void oled_showstring(uint8_t x, uint8_t y, const uint8_t *p, uint8_t size);
extern void oled_refresh_gram(void);

/* 主线程 -> OLED 线程传递的轻量只读显示快照（互斥锁保护，拷贝仅需几微秒，绝不把慢速 I2C 放进锁内） */
typedef struct {
    uint32_t seq;                                   /* 当前数据包序号 */
    uint16_t dist_cm;                               /* 雷达滤波后距离 (cm, 无目标为 999) */
    int16_t radar_angle_deg;                        /* 雷达滤波后障碍物水平角度 (deg, 无目标为 0) */
    uint8_t radar_state;                            /* 雷达障碍状态 (0/1/2) */
    uint8_t alert_level;                            /* 当前蜂鸣器报警等级 (0=安全, 1=远, 2=中, 3=危急) */
    uint8_t has_imu;                                /* 1=JY61P 在线, 0=仅雷达模式 */
    int wifi_ready;                                 /* 1=Wi-Fi UDP 就绪, 0=连接中/断线 */
    float ax_g;                                     /* X 轴加速度 (g) */
    float ay_g;                                     /* Y 轴加速度 (g) */
    float az_g;                                     /* Z 轴加速度 (g) */
    float gz_deg_s;                                 /* Z 轴偏航角速度 (deg/s) */
    float roll_deg;                                 /* 横滚角 (deg) */
    float pitch_deg;                                /* 俯仰角 (deg) */
    float yaw_deg;                                  /* 偏航角 (deg) */
} CaneDisplaySnapshot;

static CaneDisplaySnapshot s_disp_snap;             /* 跨线程共享快照缓存 */
static osMutexId_t s_disp_mutex = NULL;             /* 保护 s_disp_snap 读写一致性的 CMSIS-RTOS2 互斥锁 */
#endif

/* 跨线程共享的 Wi-Fi 状态标志（volatile 防止编译器缓存到寄存器导致线程间不可见） */
static volatile int s_wifi_ready = 0;               /* 1=已拿到 DHCP IP 且 UDP 套接字就绪 */
static volatile uint32_t s_udp_fail_streak = 0U;    /* 主线程统计的连续 UDP 发送失败次数，超限通知 Wi-Fi 线程重连 */
#if CANE_ENABLE_GAIT_MODEL
static GaitStepTracker s_gait_tracker;              /* 静态 BSS 分配 (~1.3KB)，不占用主线程栈 */
#endif

#if CANE_ENABLE_YAW_STABILIZER
/* 航向开机自动归零 + 静止 ZUPT 零漂消除器（消除开机大偏角跳变与 6 轴慢漂） */
#define CANE_YAW_ZERO_SAMPLES       30U             /* 开机前 30 帧 (0.6s) 自动锁定起始朝向为 0.0° */
#define CANE_YAW_STILL_LOCK_MS      200U            /* 连续静止 >=200ms 后启动 ZUPT 零漂估计并锁向 */
#define CANE_YAW_STILL_RATE_DPS     2.2f            /* 静止判定角速度上限 (deg/s) */
#define CANE_YAW_DRIFT_CLAMP_DPS    2.0f            /* 陀螺零漂补偿限幅 (deg/s) */

typedef struct {
    uint8_t zero_done;                              /* 1=已完成开机零点归零 */
    uint8_t zero_samples;                           /* 归零阶段累计帧数 */
    float zero_ref_yaw;                             /* 归零首帧参考角，防 ±180° 跨越平均出错 */
    float zero_delta_sum;                           /* 相对首帧的展开偏移累计 */
    uint8_t has_prev;                               /* 是否已记录上一帧 raw_yaw */
    float prev_raw_yaw;                             /* 上一帧原始 yaw (deg) */
    uint32_t prev_ms;                               /* 上一帧毫秒时间戳 */
    uint32_t still_ms;                              /* 连续静止计时 (ms) */
    uint32_t bias_cnt;                              /* ZUPT 零漂校准样本计数 */
    float drift_dps;                                /* 在线估计的航向慢漂速率 (deg/s) */
    float corr_yaw_deg;                             /* 稳定后的输出偏航角 [-180, +180] */
} CaneYawStabilizer;

static CaneYawStabilizer s_yaw_stab;

static float cane_fabsf(float x) {
    return (x < 0.0f) ? -x : x;
}

static float cane_wrap_deg_180(float deg) {
    while (deg > 180.0f) {
        deg -= 360.0f;
    }
    while (deg <= -180.0f) {
        deg += 360.0f;
    }
    return deg;
}

static void cane_yaw_stab_init(CaneYawStabilizer *st) {
    memset(st, 0, sizeof(*st));
    st->corr_yaw_deg = cane_wrap_deg_180(CANE_YAW_MOUNT_OFFSET_DEG);
}

static void cane_yaw_stab_on_timeout(CaneYawStabilizer *st) {
    /* 断流重连时保留当前航向与已学零漂，仅清空相邻帧差分状态，避免跳变 */
    st->has_prev = 0U;
    st->still_ms = 0U;
}

static float cane_yaw_stab_update(CaneYawStabilizer *st,
                                  float raw_yaw_deg, float gz_deg_s,
                                  float ax_g, float ay_g, float az_g,
                                  uint8_t mv, uint32_t now_ms) {
#if CANE_YAW_INVERT_SIGN
    raw_yaw_deg = -raw_yaw_deg;
    gz_deg_s = -gz_deg_s;
#endif
    /* 1. 开机 0.6s 自动零点归零：首包即输出 0.0° (+固定安装偏角)，消除开机跳变 */
    if (st->zero_done == 0U) {
        if (st->zero_samples == 0U) {
            st->zero_ref_yaw = raw_yaw_deg;
            st->zero_delta_sum = 0.0f;
        } else {
            st->zero_delta_sum += cane_wrap_deg_180(raw_yaw_deg - st->zero_ref_yaw);
        }
        st->zero_samples++;
        st->prev_raw_yaw = raw_yaw_deg;
        st->prev_ms = now_ms;
        st->has_prev = 1U;
        if (st->zero_samples >= CANE_YAW_ZERO_SAMPLES) {
            const float avg_zero = cane_wrap_deg_180(
                st->zero_ref_yaw + st->zero_delta_sum / (float)st->zero_samples);
            st->corr_yaw_deg = cane_wrap_deg_180((raw_yaw_deg - avg_zero) + CANE_YAW_MOUNT_OFFSET_DEG);
            st->zero_done = 1U;
            printf("[PathGuard] yaw auto-zero locked: raw_zero=%.2f deg -> out=%.2f deg\r\n",
                   (double)avg_zero, (double)st->corr_yaw_deg);
        } else {
            st->corr_yaw_deg = cane_wrap_deg_180(CANE_YAW_MOUNT_OFFSET_DEG);
        }
        return st->corr_yaw_deg;
    }

    /* 2. 断流恢复首帧仅对齐差分参考，不做大跳变 */
    if (st->has_prev == 0U) {
        st->prev_raw_yaw = raw_yaw_deg;
        st->prev_ms = now_ms;
        st->has_prev = 1U;
        return st->corr_yaw_deg;
    }

    const uint32_t dt_ms = now_ms - st->prev_ms;
    const float raw_dy = cane_wrap_deg_180(raw_yaw_deg - st->prev_raw_yaw);
    st->prev_raw_yaw = raw_yaw_deg;
    st->prev_ms = now_ms;

    if (dt_ms == 0U || dt_ms > 500U) {
        return st->corr_yaw_deg;
    }

    const float dt_s = (float)dt_ms * 0.001f;
    const float inst_dps = raw_dy / dt_s;
    const float amag_sq = ax_g * ax_g + ay_g * ay_g + az_g * az_g;
    const bool kin_still = (mv == 0U) &&
                           (cane_fabsf(gz_deg_s) < CANE_YAW_STILL_RATE_DPS) &&
                           (cane_fabsf(inst_dps) < CANE_YAW_STILL_RATE_DPS) &&
                           (amag_sq > 0.91f && amag_sq < 1.09f);

    if (kin_still) {
        st->still_ms += dt_ms;
        if (st->still_ms >= CANE_YAW_STILL_LOCK_MS) {
            /* 确认静止：在线跟踪 6 轴慢漂速率，同时锁死输出 yaw 杜绝静止漂移 */
            st->bias_cnt++;
            const float alpha = (st->bias_cnt < 30U) ? (1.0f / (float)st->bias_cnt) : 0.03f;
            float next_bias = (1.0f - alpha) * st->drift_dps + alpha * inst_dps;
            if (next_bias > CANE_YAW_DRIFT_CLAMP_DPS) next_bias = CANE_YAW_DRIFT_CLAMP_DPS;
            if (next_bias < -CANE_YAW_DRIFT_CLAMP_DPS) next_bias = -CANE_YAW_DRIFT_CLAMP_DPS;
            st->drift_dps = next_bias;
            return st->corr_yaw_deg;
        }
    } else {
        st->still_ms = 0U;
    }

    /* 行进或转弯态：扣减在线标定的慢漂速率后平滑积分 */
    st->corr_yaw_deg = cane_wrap_deg_180(st->corr_yaw_deg + (raw_dy - st->drift_dps * dt_s));
    return st->corr_yaw_deg;
}
#endif

/* ==================== 3. 可选：JY61P 一次性提速脚本（默认关闭） ==================== */
#if CANE_CONFIG_JY61P_ONCE
/* 仅当换了全新的 9600/10Hz 出厂 JY61P 模块时临时将宏置 1 执行一次，烧录生效后立即改回 0 */
static void jy61p_config_115200_100hz_once(void) {
    static const uint8_t cmd_unlock[5] = {0xFF, 0xAA, 0x69, 0x88, 0xB5}; /* 维特写寄存器解锁指令 */
    static const uint8_t cmd_100hz[5]  = {0xFF, 0xAA, 0x03, 0x09, 0x00}; /* 回传速率设 100Hz (50Hz 为 0x08) */
    static const uint8_t cmd_115200[5] = {0xFF, 0xAA, 0x04, 0x06, 0x00}; /* 波特率切 115200bps */
    static const uint8_t cmd_save[5]   = {0xFF, 0xAA, 0x00, 0x00, 0x00}; /* 保存配置到模块内部 Flash */

    printf("[PathGuard] configuring JY61P -> 115200bps / 100Hz...\r\n");
    if (jy61p_uart2_init(9600U) == 0) {
        (void)hi_uart_write(HI_UART_IDX_2, cmd_unlock, 5); hi_sleep(200);
        (void)hi_uart_write(HI_UART_IDX_2, cmd_100hz, 5);  hi_sleep(200);
        (void)hi_uart_write(HI_UART_IDX_2, cmd_115200, 5); hi_sleep(200);
        (void)hi_uart_write(HI_UART_IDX_2, cmd_save, 5);   hi_sleep(200);
    }
    if (jy61p_uart2_init(115200U) == 0) {
        (void)hi_uart_write(HI_UART_IDX_2, cmd_unlock, 5); hi_sleep(200);
        (void)hi_uart_write(HI_UART_IDX_2, cmd_save, 5);   hi_sleep(300);
    }
    printf("[PathGuard] JY61P config done!\r\n");
}
#endif

/* 在契约 02 标准 JSON 末尾 '}' 前安全追加雷达水平角度扩展字段 ,"ang":<deg>（不改冻结 cane_protocol.h，向后兼容成员 3） */
static int cane_append_radar_angle_json(char *json_buf, size_t buf_size, int base_len, int16_t angle_deg) {
    if (json_buf == NULL || base_len <= 1 || (size_t)base_len >= buf_size || json_buf[base_len - 1] != '}') {
        return base_len;                            /* 异常入参直接保留原 JSON */
    }
    const size_t remain = buf_size - (size_t)(base_len - 1);
    const int extra = snprintf(&json_buf[base_len - 1], remain, ",\"ang\":%d}", (int)angle_deg);
    if (extra < 0 || (size_t)extra >= remain) {
        json_buf[base_len - 1] = '}';               /* 缓冲不足时还原尾部花括号确保合法 */
        json_buf[base_len] = '\0';
        return base_len;
    }
    return (base_len - 1) + extra;                  /* 返回追加后的总字节数 */
}

#if CANE_ENABLE_GAIT_MODEL
/* 在契约 02 JSON 末尾 '}' 前安全追加端侧步态门控、有效步事件及处理前后同通道对比字段：
 * ,"mv":<0|1>,"mvp":<0.00>,"steps":<u32>,"step_ts":<u32 ms>,"step_span":<0.000 g>,"raw_steps":<u32>,"clean_a":<0.000 g>,"gap_flag":<0|1|2> */
static int cane_append_gait_json(char *json_buf, size_t buf_size, int base_len,
                                 uint8_t mv, float mvp, uint32_t steps,
                                 uint32_t step_ts_ms, float step_span_g,
                                 uint32_t raw_steps, float clean_a_g, uint8_t gap_flag) {
    if (json_buf == NULL || base_len <= 1 || (size_t)base_len >= buf_size || json_buf[base_len - 1] != '}') {
        return base_len;
    }
    const size_t remain = buf_size - (size_t)(base_len - 1);
    const int extra = snprintf(&json_buf[base_len - 1], remain,
                               ",\"mv\":%u,\"mvp\":%.2f,\"steps\":%u,\"step_ts\":%u,\"step_span\":%.3f,"
                               "\"raw_steps\":%u,\"clean_a\":%.3f,\"gap_flag\":%u}",
                               (unsigned int)mv, (double)mvp, (unsigned int)steps,
                               (unsigned int)step_ts_ms, (double)step_span_g,
                               (unsigned int)raw_steps, (double)clean_a_g, (unsigned int)gap_flag);
    if (extra < 0 || (size_t)extra >= remain) {
        json_buf[base_len - 1] = '}';
        json_buf[base_len] = '\0';
        return base_len;
    }
    return (base_len - 1) + extra;
}
#endif

/* ==================== 4. 后台低优先级线程 B：Wi-Fi 自动连接与断线重连守护 ==================== */
static void cane_wifi_task(void *arg) {
    (void)arg;                                      /* 消除未使用形参告警 */
    printf("[PathGuard] cane_wifi_task start!\r\n");

    while (1) {                                     /* 常驻守护循环：首次开机连网 + 运行中断线自恢复 */
        if (s_wifi_ready == 0) {
            printf("[PathGuard] connecting Wi-Fi '%s'...\r\n", CANE_WIFI_SSID);
            if (cane_wifi_udp_init(CANE_WIFI_SSID, CANE_WIFI_PASSWORD, PATHGUARD_UDP_PORT) == 0) {
                s_udp_fail_streak = 0U;             /* 清零历史失败计数 */
                s_wifi_ready = 1;                   /* 通知 50Hz 主线程开始 UDP 发包 */
                printf("[PathGuard] Wi-Fi UDP ready!\r\n");
            } else {
                printf("[PathGuard] Wi-Fi init failed, retry in %u ms\r\n",
                       (unsigned int)WIFI_RETRY_INTERVAL_MS);
                hi_sleep(WIFI_RETRY_INTERVAL_MS);   /* 间隔 5 秒重试，支持先开板子后开热点 */
            }
        } else {
            /* 已联网状态下每秒巡检一次：若主线程上报连续 2 秒 UDP 失败则判定断网并触发重连 */
            if (s_udp_fail_streak >= WIFI_FAIL_RECONNECT_STREAK) {
                printf("[PathGuard] UDP send failed %u times in a row, reconnecting Wi-Fi...\r\n",
                       (unsigned int)s_udp_fail_streak);
                s_wifi_ready = 0;                   /* 暂停发包，下一轮立刻进入重连流程 */
                s_udp_fail_streak = 0U;
            }
            hi_sleep(1000);                         /* 正常在线时几乎零 CPU 占用 */
        }
    }
}

/* ==================== 5. 后台低优先级线程 C：独立 OLED 刷新（彻底隔离慢速 I2C） ==================== */
#if CANE_ENABLE_OLED_SHOW
static void cane_oled_task(void *arg) {
    (void)arg;                                      /* 消除未使用形参告警 */
    oled_init();                                    /* 初始化 I2C0 与 SSD1306 显存 */
    oled_clear();                                   /* 仅开机清屏一次，后续定宽覆盖避免闪屏 */
    oled_showstring(0, 0, (const uint8_t *)"PathGuard Cane V2", 12);
    oled_showstring(0, 16, (const uint8_t *)"Booting Sensors...", 12);
    oled_refresh_gram();                            /* 刷新开机欢迎页 */

    CaneDisplaySnapshot snap;                       /* 线程私有快照副本，锁外慢慢格式化与刷 I2C */
    char raw[32];                                   /* 原始拼装缓冲 */
    char line[24];                                  /* 固定 20 字符宽显示行（20*6px=120px < 128px，绝不换行） */

    while (1) {
        hi_sleep(OLED_REFRESH_MS);                  /* 按 300ms 周期低速刷新，绝不抢占 50Hz 主线程 */

        if (s_disp_mutex == NULL) {
            continue;                               /* 互斥锁尚未创建时跳过 */
        }
        if (osMutexAcquire(s_disp_mutex, 50U) != osOK) {
            continue;                               /* 最多等 50ms，拿不到锁就跳帧不阻塞 */
        }
        snap = s_disp_snap;                         /* 在锁内只做一次结构体内存拷贝（< 2 微秒） */
        (void)osMutexRelease(s_disp_mutex);         /* 立刻放锁，后续慢速 I2C 传输完全在锁外执行 */

#if (CANE_OLED_SHOW_RADAR && CANE_OLED_SHOW_IMU)
        /* 模式 1：雷达 + JY61P 同屏双显 */
        /* 第 1 行 (y=0)：MS60 雷达距离 (cm)、水平角度 (deg) 与三级报警等级 (A:0~3) */
        (void)snprintf(raw, sizeof(raw), "D:%3u ANG:%+3d A:%u",
                       (unsigned int)snap.dist_cm,
                       (int)snap.radar_angle_deg,
                       (unsigned int)snap.alert_level);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 0, (const uint8_t *)line, 12);

        /* 第 2 行 (y=16)：JY61P 三轴加速度 (g) */
        (void)snprintf(raw, sizeof(raw), "A:%5.2f %5.2f %5.2f",
                       snap.ax_g, snap.ay_g, snap.az_g);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 16, (const uint8_t *)line, 12);

        /* 第 3 行 (y=32)：JY61P 欧拉姿态角 Roll / Pitch / Yaw (度) */
        (void)snprintf(raw, sizeof(raw), "R:%4.0f P:%4.0f Y:%4.0f",
                       snap.roll_deg, snap.pitch_deg, snap.yaw_deg);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 32, (const uint8_t *)line, 12);

        /* 第 4 行 (y=48)：JY61P 摆杖角速度 GZ + Wi-Fi 与 IMU 在线状态 */
        (void)snprintf(raw, sizeof(raw), "GZ:%6.1f W:%s I:%u",
                       snap.gz_deg_s,
                       (snap.wifi_ready != 0) ? "OK" : "--",
                       (unsigned int)snap.has_imu);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 48, (const uint8_t *)line, 12);

#elif CANE_OLED_SHOW_RADAR
        /* 模式 2：仅显示 MS60 毫米波雷达专属页面 */
        (void)snprintf(line, sizeof(line), "%-20.20s", "== MS60 Radar ==");
        oled_showstring(0, 0, (const uint8_t *)line, 12);

        (void)snprintf(raw, sizeof(raw), "Dist:%3u cm  ST:%u",
                       (unsigned int)snap.dist_cm,
                       (unsigned int)snap.radar_state);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 16, (const uint8_t *)line, 12);

        (void)snprintf(raw, sizeof(raw), "Angle:%+4d deg",
                       (int)snap.radar_angle_deg);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 32, (const uint8_t *)line, 12);

        (void)snprintf(raw, sizeof(raw), "Alert:%u W:%s #%04u",
                       (unsigned int)snap.alert_level,
                       (snap.wifi_ready != 0) ? "OK" : "--",
                       (unsigned int)(snap.seq % 10000U));
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 48, (const uint8_t *)line, 12);

#elif CANE_OLED_SHOW_IMU
        /* 模式 3：仅显示 JY61P IMU 姿态专属页面 */
        (void)snprintf(raw, sizeof(raw), "IMU:%u W:%s #%06u",
                       (unsigned int)snap.has_imu,
                       (snap.wifi_ready != 0) ? "OK" : "--",
                       (unsigned int)(snap.seq % 1000000U));
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 0, (const uint8_t *)line, 12);

        (void)snprintf(raw, sizeof(raw), "A:%5.2f %5.2f %5.2f",
                       snap.ax_g, snap.ay_g, snap.az_g);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 16, (const uint8_t *)line, 12);

        (void)snprintf(raw, sizeof(raw), "R:%4.0f P:%4.0f Y:%4.0f",
                       snap.roll_deg, snap.pitch_deg, snap.yaw_deg);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 32, (const uint8_t *)line, 12);

        (void)snprintf(raw, sizeof(raw), "GZ:%6.1f deg/s",
                       snap.gz_deg_s);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 48, (const uint8_t *)line, 12);

#else
        /* 模式 4：雷达与 IMU 显示均关闭时的极简心跳状态页 */
        (void)snprintf(line, sizeof(line), "%-20.20s", "PathGuard Cane V2");
        oled_showstring(0, 0, (const uint8_t *)line, 12);
        (void)snprintf(raw, sizeof(raw), "WiFi:%s  IMU:%u",
                       (snap.wifi_ready != 0) ? "OK" : "--",
                       (unsigned int)snap.has_imu);
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 16, (const uint8_t *)line, 12);
        (void)snprintf(raw, sizeof(raw), "Seq: #%06u",
                       (unsigned int)(snap.seq % 1000000U));
        (void)snprintf(line, sizeof(line), "%-20.20s", raw);
        oled_showstring(0, 32, (const uint8_t *)line, 12);
        (void)snprintf(line, sizeof(line), "%-20.20s", "OLED Radar/IMU OFF");
        oled_showstring(0, 48, (const uint8_t *)line, 12);
#endif

        /* 将整页显存一次性经 I2C 刷到 SSD1306 屏幕（耗时数十毫秒，但完全不影响 50Hz 主任务） */
        oled_refresh_gram();
    }
}
#endif

/* ==================== 6. 核心主线程 A：50Hz 精确节拍传感器采集与 UDP 发包 ==================== */
static void cane_main_task(void *arg) {
    (void)arg;                                      /* 消除未使用形参告警 */
    printf("[PathGuard] cane_main_task start!\r\n");

    hi_sleep(1000);                                 /* 上电等待 1 秒，让 JY61P 与 MS60 雷达完成内部复位自检 */

#if CANE_CONFIG_JY61P_ONCE
    jy61p_config_115200_100hz_once();               /* 默认关闭，仅全新出厂模块一次性提速用 */
#endif

    /* 初始化 JY61P 所在 UART2（失败时仅告警并以降级仅雷达模式继续运行，不卡死整机） */
    const bool imu_uart_ok = (jy61p_uart2_init(JY61P_BAUDRATE) == 0);
    printf("[PathGuard] jy61p_uart2_init(%u): %s\r\n",
           (unsigned int)JY61P_BAUDRATE, imu_uart_ok ? "OK" : "FAILED");

    /* 初始化 MS60 毫米波雷达所在 UART1（未插雷达时仍能正常初始化，读出按契约默认 d=999, st=0） */
    bool radar_uart_ok = (ms60_uart1_init(MS60_BAUDRATE) == 0);
    printf("[PathGuard] ms60_uart1_init(%u): %s\r\n",
           (unsigned int)MS60_BAUDRATE, radar_uart_ok ? "OK" : "FAILED");
    if (radar_uart_ok) {
        ms60_radar_send_probe(); /* 发送 0xD1 打开雷达感应 + 0xFE 查版本号 */
    }

#if CANE_ENABLE_BUZZER
    /* 初始化主板无源蜂鸣器 (GPIO14/PWM5)，并执行 150ms 开机自检 */
    const bool alert_ok = (cane_alert_init() == 0);
    printf("[PathGuard] cane_alert_init(BEEP=IO14_PWM5): %s\r\n",
           alert_ok ? "OK" : "FAILED");
    if (alert_ok && CANE_ALERT_SELFTEST_MS > 0U) {
        cane_alert_self_test(CANE_ALERT_SELFTEST_MS); /* 上电短鸣一声，验证 IO14->BP 接线正常 */
    }
#else
    /* 蜂鸣器关闭态：仍把 GPIO14 初始化为强低电平 0V，防止插着 14<->BP 排线时浮空误响或线圈发热 */
    (void)cane_alert_init();
    cane_alert_stop();
    printf("[PathGuard] buzzer disabled (CANE_ENABLE_BUZZER=0)\r\n");
#endif

    /* 创建 Wi-Fi 后台自动连接与重连线程（低优先级，绝不阻塞主循环启动与 50Hz 采样） */
    osThreadAttr_t wifi_attr;
    memset(&wifi_attr, 0, sizeof(wifi_attr));
    wifi_attr.name = "CaneWifiTask";
    wifi_attr.stack_size = CANE_WIFI_STACK_SIZE;
    wifi_attr.priority = osPriorityBelowNormal;     /* 优先级低于 50Hz 主采集线程 */
    if (osThreadNew(cane_wifi_task, NULL, &wifi_attr) == NULL) {
        printf("[PathGuard] create CaneWifiTask failed!\r\n");
    }

#if CANE_ENABLE_OLED_SHOW
    /* 初始化显示快照默认值，并创建互斥锁 + 独立低优先级 OLED 刷新线程 */
    memset(&s_disp_snap, 0, sizeof(s_disp_snap));
    s_disp_snap.dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
    s_disp_mutex = osMutexNew(NULL);                /* 创建普通 CMSIS-RTOS2 互斥锁 */
    if (s_disp_mutex != NULL) {
        osThreadAttr_t oled_attr;
        memset(&oled_attr, 0, sizeof(oled_attr));
        oled_attr.name = "CaneOledTask";
        oled_attr.stack_size = CANE_OLED_STACK_SIZE;
        oled_attr.priority = osPriorityBelowNormal; /* 优先级低于主循环，慢速 I2C 随时可被 50Hz 抢占 */
        if (osThreadNew(cane_oled_task, NULL, &oled_attr) == NULL) {
            printf("[PathGuard] create CaneOledTask failed!\r\n");
        }
    }
#endif

    /* 初始化契约 02 数据包结构体（初始无目标 d=999, st=0, has_imu=0） */
    CaneUdpPacket pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
    pkt.radar_state = 0U;
#if CANE_ENABLE_GAIT_MODEL
    gait_tracker_init(&s_gait_tracker, CANE_GAIT_THRESHOLD);
    printf("[PathGuard] gait_tracker_init(model=%s, thr=%.3f, bss=%uB)\r\n",
           GAIT_MODEL_NAME, (double)CANE_GAIT_THRESHOLD, (unsigned int)sizeof(s_gait_tracker));
    uint32_t gait_infer_cnt = 0U;
    uint32_t gait_infer_last_us = 0U;
    uint32_t gait_infer_max_us = 0U;
    uint64_t gait_infer_sum_us = 0ULL;
#endif
#if CANE_ENABLE_YAW_STABILIZER
    cane_yaw_stab_init(&s_yaw_stab);
#endif

    uint8_t rx_buf[64];                             /* UART2 单次读取临时缓冲 */
    char json_buf[320];                             /* 契约 JSON 序列化缓冲（含 ang + 步态 5 扩展字段约 215B） */
    uint32_t rx_bytes_total = 0U;                   /* 累计收到 JY61P 字节数（诊断统计） */
    uint32_t ok_frames = 0U;                        /* 累计解析成功 JY61P 帧数（诊断统计） */
    uint32_t last_print_ms = 0U;                    /* 上次串口抽样打印时刻 */
    uint32_t last_imu_ms = 0U;                      /* 最近一次收到合法 JY61P 帧的时刻 */
    uint32_t udp_ok = 0U;                           /* 累计 UDP 发送成功包数 */
    uint32_t udp_fail = 0U;                         /* 累计 UDP 发送失败包数 */
    const uint32_t radar_baud_cur = MS60_BAUDRATE;  /* 实测锁定 115200bps */

    /* ==================== 主循环：严格 20ms (50Hz) 精确节拍 ==================== */
    while (1) {
        /* 0. 记录本轮周期起始时刻，供末尾计算精确剩余休眠时间 */
        const uint32_t loop_start_ms = (uint32_t)hi_get_milli_seconds();

        /* 1. 非阻塞吸干 UART2 中积压的 JY61P 字节流并喂给 11 字节状态机（上限 512B 防死循环） */
        if (imu_uart_ok) {
            uint32_t drained = 0U;
            while (drained < 512U) {
                hi_s32 n = hi_uart_read(HI_UART_IDX_2, rx_buf, (hi_u32)sizeof(rx_buf));
                if (n <= 0) {
                    break;                          /* 缓冲区已清空，立刻退出 */
                }
                drained += (uint32_t)n;
                rx_bytes_total += (uint32_t)n;
                for (hi_s32 i = 0; i < n; ++i) {
                    if (jy61p_parse_byte(rx_buf[i], &pkt)) {
                        ok_frames++;                /* 成功解出一帧 0x51/0x52/0x53 */
                        last_imu_ms = (uint32_t)hi_get_milli_seconds();
                    }
                }
            }
        }

        /* 2. 非阻塞读取并过滤 MS60 毫米波雷达数据（同步获取滤波距离、状态与水平角度） */
        int16_t radar_ang_deg = 0;
        if (radar_uart_ok) {
            uint16_t radar_dist = PATHGUARD_RADAR_NO_TARGET_CM;
            uint8_t radar_st = 0U;
            if (ms60_radar_read_filtered(&radar_dist, &radar_st)) {
                pkt.dist_cm = radar_dist;           /* 更新滤波后前方最近障碍距离 (cm) */
                pkt.radar_state = radar_st;         /* 更新障碍物状态 (0=无, 1=动, 2=静) */
                radar_ang_deg = ms60_radar_get_filtered_angle_deg(); /* 同步取出滤波后水平角度 (deg) */
            }
        } else {
            pkt.dist_cm = PATHGUARD_RADAR_NO_TARGET_CM;
            pkt.radar_state = 0U;
            radar_ang_deg = 0;
        }

        const uint32_t now_ms = (uint32_t)hi_get_milli_seconds();

#if CANE_ENABLE_BUZZER
        /* 2.5 非阻塞刷新主板无源蜂鸣器：雷达检出 <=150cm 障碍物时自动按距离三级鸣响 (150/100/50cm) */
        if (alert_ok) {
            cane_alert_update(pkt.dist_cm, pkt.radar_state, now_ms);
        }
#endif

        /* 3. 双模超时降级保护：超过 1 秒未收到 JY61P 数据则清零 IMU 字段并置 has_imu=0（无缝退回手机 IMU） */
        if (pkt.has_imu == 1U && (now_ms - last_imu_ms) > IMU_TIMEOUT_MS) {
            pkt.has_imu = 0U;
            pkt.ax_g = 0.0f;
            pkt.ay_g = 0.0f;
            pkt.az_g = 0.0f;
            pkt.gz_deg_s = 0.0f;
            pkt.roll_deg = 0.0f;
            pkt.pitch_deg = 0.0f;
            pkt.yaw_deg = 0.0f;
        }

#if CANE_ENABLE_GAIT_MODEL
        /* 3.5 端侧 50Hz 步态门控与抗晃动累计计步（每 10 帧推理一次并用 hi_get_us 实测微秒耗时） */
        if (pkt.has_imu == 1U) {
            const hi_u64 gait_t0_us = hi_get_us();
            const uint8_t did_infer = gait_tracker_push_50hz(&s_gait_tracker,
                                                             pkt.ax_g, pkt.ay_g, pkt.az_g,
                                                             pkt.gz_deg_s, pkt.roll_deg, pkt.pitch_deg,
                                                             now_ms);
            if (did_infer != 0U) {
                const uint32_t dt_us = (uint32_t)(hi_get_us() - gait_t0_us);
                gait_infer_cnt++;
                gait_infer_last_us = dt_us;
                gait_infer_sum_us += (uint64_t)dt_us;
                if (dt_us > gait_infer_max_us) {
                    gait_infer_max_us = dt_us;
                }
            }
        } else {
            gait_tracker_on_timeout(&s_gait_tracker);
        }
#endif

#if CANE_ENABLE_YAW_STABILIZER
        /* 3.6 端侧航向归零与静止 ZUPT 防漂移（不改写 pkt.yaw_deg 原始解析缓冲，打包到副本 tx_pkt 上报） */
        CaneUdpPacket tx_pkt = pkt;
        if (pkt.has_imu == 1U) {
#if CANE_ENABLE_GAIT_MODEL
            const uint8_t cur_mv = s_gait_tracker.mv;
#else
            const uint8_t cur_mv = 0U;
#endif
            tx_pkt.yaw_deg = cane_yaw_stab_update(&s_yaw_stab,
                                                  pkt.yaw_deg, pkt.gz_deg_s,
                                                  pkt.ax_g, pkt.ay_g, pkt.az_g,
                                                  cur_mv, now_ms);
#if CANE_YAW_INVERT_SIGN
            tx_pkt.gz_deg_s = -pkt.gz_deg_s;
#endif
        } else {
            cane_yaw_stab_on_timeout(&s_yaw_stab);
        }
#else
        CaneUdpPacket tx_pkt = pkt;
#endif

        /* 4. 递增包序号、打上时间戳、序列化为契约 02 JSON 并追加雷达角度与端侧步态字段 */
        pkt.seq++;
        pkt.ts_ms = now_ms;
        tx_pkt.seq = pkt.seq;
        tx_pkt.ts_ms = now_ms;
        const int base_json_len = cane_packet_to_json(&tx_pkt, json_buf, sizeof(json_buf));
        const int ang_json_len = cane_append_radar_angle_json(json_buf, sizeof(json_buf), base_json_len, radar_ang_deg);
#if CANE_ENABLE_GAIT_MODEL
        const int json_len = cane_append_gait_json(json_buf, sizeof(json_buf), ang_json_len,
                                                   s_gait_tracker.mv, s_gait_tracker.mvp,
                                                   s_gait_tracker.total_steps,
                                                   s_gait_tracker.last_step_ms,
                                                   s_gait_tracker.last_step_span_g,
                                                   s_gait_tracker.raw_steps,
                                                   s_gait_tracker.clean_a,
                                                   s_gait_tracker.gap_flag);
#else
        const int json_len = ang_json_len;
#endif

        /* 5. 若 Wi-Fi 守护线程已报告联网就绪，则立即经 UDP 8888 发出本帧 JSON */
        const int wifi_now = s_wifi_ready;
        if (wifi_now != 0 && json_len > 0 && (size_t)json_len < sizeof(json_buf)) {
            if (cane_udp_send_json(json_buf, (size_t)json_len) >= 0) {
                udp_ok++;                           /* 累计发包成功数 */
                s_udp_fail_streak = 0U;             /* 一旦发包成功立即清零连续失败计数 */
            } else {
                udp_fail++;                         /* 累计发包失败数 */
                s_udp_fail_streak++;                /* 供后台 Wi-Fi 线程监测是否需要重连 */
            }
        }

        /* 6. 非阻塞更新 OLED 共享快照（timeout=0：若 OLED 恰好在拷数据就跳过本次，绝不拖慢 50Hz 主循环） */
#if CANE_ENABLE_OLED_SHOW
        if (s_disp_mutex != NULL && osMutexAcquire(s_disp_mutex, 0U) == osOK) {
            s_disp_snap.seq = pkt.seq;
            s_disp_snap.dist_cm = pkt.dist_cm;
            s_disp_snap.radar_angle_deg = radar_ang_deg;
            s_disp_snap.radar_state = pkt.radar_state;
            s_disp_snap.alert_level = (uint8_t)cane_alert_get_level();
            s_disp_snap.has_imu = pkt.has_imu;
            s_disp_snap.wifi_ready = wifi_now;
            s_disp_snap.ax_g = pkt.ax_g;
            s_disp_snap.ay_g = pkt.ay_g;
            s_disp_snap.az_g = pkt.az_g;
            s_disp_snap.gz_deg_s = pkt.gz_deg_s;
            s_disp_snap.roll_deg = tx_pkt.roll_deg;
            s_disp_snap.pitch_deg = tx_pkt.pitch_deg;
            s_disp_snap.yaw_deg = tx_pkt.yaw_deg;
            (void)osMutexRelease(s_disp_mutex);
        }
#endif

        /* 7. 每 200ms (5Hz) 向 UART0 抽样打印一行完整状态与 JSON，便于串口助手联调观察 */
        if ((now_ms - last_print_ms) >= PRINT_INTERVAL_MS) {
            last_print_ms = now_ms;
            uint32_t r_rx = 0U, r_ok = 0U, r_crc = 0U;
            uint8_t r_type = 0xFFU;
            uint16_t r_dist = PATHGUARD_RADAR_NO_TARGET_CM;
            int16_t r_ang = 0;
            ms60_radar_get_diag(&r_rx, &r_ok, &r_crc, &r_type, &r_dist, &r_ang);
#if CANE_ENABLE_GAIT_MODEL
            const uint32_t gait_avg_us = (gait_infer_cnt > 0U)
                                         ? (uint32_t)(gait_infer_sum_us / (uint64_t)gait_infer_cnt)
                                         : 0U;
            printf("[PathGuard][imu=%u/%u,rad=%u/%u/%u(b=%u,t=%u,d=%u,ang=%d),udp=%u/%u,w=%d,a=%u,g_us=%u/%u/%u] %s\r\n",
                   (unsigned int)rx_bytes_total, (unsigned int)ok_frames,
                   (unsigned int)r_rx, (unsigned int)r_ok, (unsigned int)r_crc,
                   (unsigned int)radar_baud_cur, (unsigned int)r_type,
                   (unsigned int)r_dist, (int)r_ang,
                   (unsigned int)udp_ok, (unsigned int)udp_fail,
                   wifi_now, (unsigned int)cane_alert_get_level(),
                   (unsigned int)gait_infer_last_us, (unsigned int)gait_avg_us, (unsigned int)gait_infer_max_us,
                   json_buf);
#else
            printf("[PathGuard][imu=%u/%u,rad=%u/%u/%u(b=%u,t=%u,d=%u,ang=%d),udp=%u/%u,w=%d,a=%u] %s\r\n",
                   (unsigned int)rx_bytes_total, (unsigned int)ok_frames,
                   (unsigned int)r_rx, (unsigned int)r_ok, (unsigned int)r_crc,
                   (unsigned int)radar_baud_cur, (unsigned int)r_type,
                   (unsigned int)r_dist, (int)r_ang,
                   (unsigned int)udp_ok, (unsigned int)udp_fail,
                   wifi_now, (unsigned int)cane_alert_get_level(), json_buf);
#endif
        }

        /* 8. 严格 20ms 精确节拍休眠：扣除本轮逻辑耗时，保证发包频率紧贴 50.0Hz 且至少让出 1ms 防任务饥饿 */
        const uint32_t elapsed_ms = (uint32_t)hi_get_milli_seconds() - loop_start_ms;
        const uint32_t sleep_ms = (elapsed_ms < PATHGUARD_REPORT_PERIOD_MS)
                                  ? (PATHGUARD_REPORT_PERIOD_MS - elapsed_ms)
                                  : 1U;
        hi_sleep(sleep_ms);
    }
}

/* ==================== 7. OpenHarmony SYS_RUN 开机自启动入口 ==================== */
static void cane_app_entry(void) {
    osThreadAttr_t attr;
    memset(&attr, 0, sizeof(attr));                 /* 线程属性清零 */
    attr.name = "CaneMainTask";                     /* 主线程名称 */
    attr.stack_size = CANE_MAIN_STACK_SIZE;         /* 8KB 任务栈 */
    attr.priority = osPriorityNormal;               /* 常规优先级（高于 Wi-Fi 重连与 OLED 显示线程） */

    if (osThreadNew(cane_main_task, NULL, &attr) == NULL) {
        printf("[PathGuard] osThreadNew(CaneMainTask) failed!\r\n");
    }
}

SYS_RUN(cane_app_entry);                            /* 注册到 OpenHarmony 启动表，上电自动执行 */
