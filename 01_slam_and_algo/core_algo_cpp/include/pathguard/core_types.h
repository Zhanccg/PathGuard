#pragma once
/**
 * @file core_types.h
 * @brief PathGuard 核心算法数据结构 (成员 1 维护，成员 3 直接包含使用)
 * @note 对应契约: contracts/03_algo_and_qt_hub_contract.md
 */

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pathguard {

constexpr double kPi = 3.14159265358979323846;
inline double DegToRad(double deg) { return deg * (kPi / 180.0); }
inline double RadToDeg(double rad) { return rad * (180.0 / kPi); }
inline double WrapToPi(double rad) {
    while (rad > kPi) rad -= 2.0 * kPi;
    while (rad <= -kPi) rad += 2.0 * kPi;
    return rad;
}

struct Point2M {
    double x_m{0.0};
    double y_m{0.0};
};

struct GridIndex {
    int col{0};
    int row{0};
    bool operator==(const GridIndex& o) const { return col == o.col && row == o.row; }
};

struct MapMetaInfo {
    int width_px{0};
    int height_px{0};
    double resolution_m{0.05};
    double origin_x_m{0.0};
    double origin_y_m{0.0};
};

/** 统一 IMU 安装来源：兼容 [导盲杖 JY61P]、[鸿蒙手机自带 IMU] 与 [腰部佩戴 JY61P] */
enum class ImuSource : uint8_t {
    CaneExternalImu  = 0,  ///< 导盲杖内 JY61P (需考虑杖体倾斜安装角度补偿)
    HarmonyPhoneImu  = 1,  ///< 0成本备选方案：鸿蒙手机自带 IMU
    WaistExternalImu = 2   ///< 腰部佩戴 JY61P（用于深度学习步态模型与主航向估计）
};

/** 毫米波雷达与 IMU 的安装姿态关系 */
enum class RadarMountMode : uint8_t {
    CanePitchCompensated = 0,  ///< 雷达与 IMU 同装于导盲杖，使用 radar_mount_pitch_offset_deg (默认42°) 校验并投影
    WaistHorizontal      = 1,  ///< 雷达与 IMU 同水平装于腰部，使用 waist_radar_pitch_offset_deg (默认0°) 校验
    IndependentUnaligned = 2   ///< IMU 在腰部而雷达独立装于杖体/胸前，不拿腰部俯仰角误过滤雷达测距
};

/** 雷达测距有效性显式状态（严禁把“俯仰超限/断流失效”误当成“前方畅通”） */
enum class RadarValidity : uint8_t {
    ValidClear             = 0,  ///< 测距有效，前方无障碍
    ValidObstacle          = 1,  ///< 测距有效，探测到障碍物
    InvalidPitchOutOfRange = 2,  ///< 姿态俯仰角超限，本次测距无效（不可视作前方畅通）
    InvalidTimeoutOrNoData = 3   ///< 无有效雷达数据或超量程
};

/** 深度学习步态识别动作类别（与 ONNX/Python 7 类标签顺序一致） */
enum class GaitActivity : uint8_t {
    Walk      = 0,
    SlowWalk  = 1,
    ShortStep = 2,
    Turn      = 3,
    Stop      = 4,
    Shake     = 5,
    StartStop = 6,
    Unknown   = 255
};

/** PDR 计步来源（运行时严格单选，严禁传统波峰与深度学习重复累计） */
enum class StepInputSource : uint8_t {
    LegacyPeakDetector = 0,  ///< 传统加速度波峰检测 + Weinberg 步长（对照基线 / 备用方案）
    DeepLearningGait   = 1   ///< ONNX Runtime 深度学习步态模型驱动（推荐主模式）
};

struct ImuSample {
    ImuSource source{ImuSource::CaneExternalImu};
    uint64_t timestamp_ms{0};
    double ax_g{0.0};
    double ay_g{0.0};
    double az_g{1.0};
    double gz_deg_s{0.0};
    double roll_deg{0.0};
    double pitch_deg{-42.0};
    double yaw_deg{0.0};
    // v2.1 向后兼容扩展字段：供腰部 JY61P 步态识别模型进行完整 6 轴输入与四元数重力对齐
    double gx_deg_s{0.0};
    double gy_deg_s{0.0};
    double q0{1.0};
    double q1{0.0};
    double q2{0.0};
    double q3{0.0};
};

/** 毫米波雷达测距输入结构体 (来自成员 2 Hi3861 UDP:8888) */
struct RadarSample {
    uint64_t timestamp_ms{0};
    uint16_t dist_cm{999};  ///< 999 表示前方无障碍物
    uint8_t state{0};       ///< 0=无障碍, 1=运动/突发障碍, 2=静止障碍
};

/** ONNX Runtime / Python 步态识别模型实时输出（每 100ms 产生一次更新） */
struct GaitModelOutput {
    uint64_t timestamp_ms{0};
    GaitActivity activity{GaitActivity::Unknown};
    bool step_event{false};
    uint32_t model_total_steps{0};
    double confidence{0.0};
    double step_prob{0.0};
    double estimated_step_length_m{0.0};  ///< Turn/Stop/Shake 应为 0.0（原地转身不误推位移）
    bool stream_valid{true};              ///< false 表示传感器断流/重启重预热中，暂停前进定位
};

struct PoseEstimate {
    double x_m{0.0};
    double y_m{0.0};
    double walk_yaw_rad{0.0};     ///< 人体前进主航向 (-pi, pi]
    double sensor_yaw_rad{0.0};   ///< 导盲杖/腰部传感器瞬时朝向 (-pi, pi]
    double pitch_deg{-42.0};
    uint32_t step_count{0};
    bool map_clamped{false};      ///< 本步是否触发了防穿墙地图匹配拉回
    // v2.3 粒子滤波实时不确定度与自标定诊断字段
    double pos_std_m{0.0};                     ///< 后验 2D 位置标准差 (m)
    double yaw_std_deg{0.0};                   ///< 后验航向标准差 (deg)
    double estimated_stride_scale{1.0};        ///< 在线自适应步长比例因子
    double estimated_gyro_z_bias_deg_s{0.0};   ///< ZUPT 在线估计的 Z 轴陀螺零偏 (deg/s)
    double localization_confidence{1.0};       ///< 定位置信度 [0.0, 1.0]
};

struct DetectedObstacle {
    double x_m{0.0};
    double y_m{0.0};
    double horiz_dist_m{9.99};
};

struct LocalizationOutput {
    PoseEstimate pose;
    double filtered_accel_mag_g{0.0};
    bool step_detected{false};
    double radar_horiz_dist_m{9.99};
    std::optional<DetectedObstacle> detected_dynamic_obstacle;
    // v2.2 扩展状态字段
    RadarValidity radar_validity{RadarValidity::InvalidTimeoutOrNoData};
    GaitActivity current_activity{GaitActivity::Unknown};
    bool nav_paused{false};       ///< 传感器断流/重启预热期间置 true，提示暂停导航指令
};

enum class AlertLevel : uint8_t {
    Safe        = 0,
    Notice      = 1,
    ReplanAvoid = 2,
    DangerStop  = 3
};

enum class VibrationMode : uint8_t {
    None        = 0,
    PulseNotice = 1,
    AvoidLeft   = 2,
    AvoidRight  = 3,
    StopDanger  = 4
};

struct GuidanceOutput {
    double remain_dist_m{0.0};
    AlertLevel alert_level{AlertLevel::Safe};
    VibrationMode vibration_mode{VibrationMode::None};
    bool should_speak_now{false};
    bool is_urgent_tts{false};
    std::string tts_text;
    bool arrived_at_goal{false};
};

struct NavPlanResult {
    bool success{false};
    bool is_replan{false};
    double compute_time_ms{0.0};
    double total_length_m{0.0};
    std::vector<Point2M> pruned_waypoints;
    GuidanceOutput initial_guidance;
};

struct AlgorithmConfig {
    double weinberg_k{0.45};
    double inflation_core_radius_m{0.22};
    double inflation_cost_radius_m{0.55};
    double radar_mount_pitch_offset_deg{42.0};
    double dynamic_obs_trigger_dist_m{1.80};
    uint64_t temporal_obs_ttl_ms{15000};
    // v2.2 安装姿态与计步源配置
    RadarMountMode radar_mount_mode{RadarMountMode::CanePitchCompensated};
    double waist_radar_pitch_offset_deg{0.0};
    double radar_pitch_tolerance_deg{25.0};
    StepInputSource step_source{StepInputSource::LegacyPeakDetector};
    // v2.3 地图+雷达自适应粒子滤波定位配置 (MCL-PDR)
    bool enable_particle_filter{true};
    int particle_count{256};
    bool enable_radar_localization_aid{true};
    bool enable_zupt_gyro_calibration{true};
    bool enable_corridor_heading_aid{true};
    double initial_pos_std_m{0.05};
    double initial_yaw_std_deg{2.5};
    double initial_stride_scale_std{0.06};
    uint32_t localization_rng_seed{2026};
};

}  // namespace pathguard
