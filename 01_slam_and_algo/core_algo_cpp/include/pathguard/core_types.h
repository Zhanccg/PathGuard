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

/** 统一 IMU 输入结构体：同时兼容 [成员2 导盲杖外置 JY61P] 与 [成员4 鸿蒙手机自带 IMU] */
enum class ImuSource : uint8_t {
    CaneExternalImu = 0,  ///< 导盲杖内 JY61P (需考虑扫杖航向摆动解耦与俯仰角补偿)
    HarmonyPhoneImu = 1   ///< 0成本备选方案：鸿蒙手机自带 IMU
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
};

/** 毫米波雷达测距输入结构体 (来自成员 2 Hi3861 UDP:8888) */
struct RadarSample {
    uint64_t timestamp_ms{0};
    uint16_t dist_cm{999};  ///< 999 表示前方无障碍物
    uint8_t state{0};       ///< 0=无障碍, 1=运动/突发障碍, 2=静止障碍
};

struct PoseEstimate {
    double x_m{0.0};
    double y_m{0.0};
    double walk_yaw_rad{0.0};     ///< 人体前进主航向 (-pi, pi]
    double sensor_yaw_rad{0.0};   ///< 导盲杖/手机瞬时朝向 (-pi, pi]
    double pitch_deg{-42.0};
    uint32_t step_count{0};
    bool map_clamped{false};      ///< 本步是否触发了防穿墙地图匹配拉回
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
};

}  // namespace pathguard