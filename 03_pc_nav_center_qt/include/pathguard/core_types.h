#pragma once
/**
 * @file core_types.h
 * @brief PathGuard PC 端核心算法库与 Qt/QML 中枢共享数据结构 (C++17)
 * @note 对应契约文档: contracts/03_cpp_algorithm_contract.md
 *       所有物理量字段均强制携带单位后缀 (_m, _cm, _rad, _deg, _ms, _g)，严禁混用单位！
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

/** 二维世界物理点 (ROS 右手系: +X向右, +Y向上, 单位: 米) */
struct Point2M {
    double x_m{0.0};
    double y_m{0.0};
};

/** 二维栅格像素索引 (图像坐标系: 左上角(0,0), +col向右, +row向下) */
struct GridIndex {
    int col{0};
    int row{0};
    bool operator==(const GridIndex& o) const { return col == o.col && row == o.row; }
};

/** 栅格基础占据类别 */
enum class CellState : uint8_t {
    Free     = 0,  ///< 白色自由可通行区
    Occupied = 1,  ///< 黑色静态墙体/障碍物
    Unknown  = 2   ///< 灰色未扫描区域 (规划时默认禁行)
};

/** 地图几何元数据 (由 map.yaml 解析得到) */
struct MapMetaInfo {
    int width_px{0};
    int height_px{0};
    double resolution_m{0.05};  ///< 米/像素 (典型 0.05m)
    double origin_x_m{0.0};     ///< 左下角物理原点 X
    double origin_y_m{0.0};     ///< 左下角物理原点 Y
};

/** 无障碍语义兴趣点 (由 *_pois.json 解析得到) */
struct SemanticPoi {
    std::string id;
    std::string name;
    std::string category;
    double x_m{0.0};
    double y_m{0.0};
    std::string voice_hint;
};

/** 来自 UDP 8888 (或 VirtualCaneSim) 的单帧导盲杖原始传感输入 (50Hz) */
struct CaneImuRadarSample {
    uint32_t seq{0};
    uint64_t timestamp_ms{0};
    double ax_g{0.0};
    double ay_g{0.0};
    double az_g{1.0};
    double gz_deg_s{0.0};
    double roll_deg{0.0};
    double pitch_deg{-42.0};
    double yaw_deg{0.0};
    uint16_t radar_dist_cm{999};  ///< 999 表示无障碍
    uint8_t radar_state{0};       ///< 0=无障碍, 1=运动/显著障碍, 2=微动/静止障碍
};

/** 融合定位与导盲杖摆动解耦后的实时位姿 */
struct PoseEstimate {
    double x_m{0.0};
    double y_m{0.0};
    double walk_yaw_rad{0.0};     ///< 解耦扫杖摆动后的人体行进主航向 (-pi, pi]
    double cane_yaw_rad{0.0};     ///< 导盲杖瞬时杖头朝向 (-pi, pi]，用于雷达点云投影
    double cane_pitch_deg{-42.0}; ///< 导盲杖实时俯仰角
    uint32_t step_count{0};       ///< 累计有效迈步次数
    bool map_clamped{false};      ///< 本帧是否触发了防穿墙几何拉回纠偏
};

/** 毫米波雷达空间投影检出的突发动态障碍物点 */
struct DetectedObstacle {
    double x_m{0.0};
    double y_m{0.0};
    double horiz_dist_m{9.99};
    double confidence{1.0};
};

/** 定位引擎单帧更新完整输出 */
struct LocalizationOutput {
    PoseEstimate pose;
    double filtered_accel_mag_g{0.0};  ///< 滤波后去重力合加速度 (供 QML 实时示波器绘制)
    bool step_detected_this_frame{false};
    double radar_horiz_dist_m{9.99};   ///< 俯仰补偿后的水平有效距离 (无目标为 9.99)
    std::optional<DetectedObstacle> detected_dynamic_obstacle;
};

/** 危险预警等级 (同步至 QML 大屏与鸿蒙手机) */
enum class AlertLevel : uint8_t {
    Safe        = 0,  ///< 畅通
    Notice      = 1,  ///< 1.2m ~ 2.0m 轻柔提示
    ReplanAvoid = 2,  ///< 突发障碍阻挡路线，触发局部重规划绕行
    DangerStop  = 3   ///< <= 0.5m 紧急刹停
};

/** 鸿蒙手机线性马达震动模式编码 */
enum class VibrationMode : uint8_t {
    None        = 0,
    PulseNotice = 1,
    AvoidLeft   = 2,
    AvoidRight  = 3,
    StopDanger  = 4
};

/** 实时语音与震动引导指令 */
struct GuidanceOutput {
    double remain_dist_m{0.0};
    AlertLevel alert_level{AlertLevel::Safe};
    VibrationMode vibration_mode{VibrationMode::None};
    bool should_speak_now{false};
    bool is_urgent_tts{false};  ///< true 时鸿蒙端立即打断旧语音插播
    std::string tts_text;
    bool arrived_at_goal{false};
};

/** A* 路径规划结果 */
struct NavPlanResult {
    bool success{false};
    bool is_replan{false};
    double compute_time_ms{0.0};              ///< 算法耗时 (用于大屏性能展示)
    double total_length_m{0.0};
    std::vector<Point2M> dense_grid_path;     ///< 原始栅格折线 (可选调试展示)
    std::vector<Point2M> pruned_waypoints;    ///< 视线简化后的稀疏关键导航点 (下发鸿蒙端)
    GuidanceOutput initial_guidance;          ///< 规划完成瞬间的首条播报指令
};

/** 在线可调核心算法超参数 (支持 QML 控制台滑块实时热更新) */
struct AlgorithmConfig {
    double weinberg_k{0.45};                   ///< Weinberg 步长标定系数
    double inflation_core_radius_m{0.22};      ///< 绝对禁行碰撞膨胀半径 (m)
    double inflation_cost_radius_m{0.55};      ///< 软安全代价衰减外径 (m)
    double radar_mount_pitch_offset_deg{42.0}; ///< 雷达斜面支架补偿倾角 (deg)
    double dynamic_obs_trigger_dist_m{1.80};   ///< 触发突发障碍判定的最大探测距离 (m)
    uint64_t temporal_obs_ttl_ms{15000};       ///< 临时障碍物自动衰减清除生存期 (ms)
};

}  // namespace pathguard
