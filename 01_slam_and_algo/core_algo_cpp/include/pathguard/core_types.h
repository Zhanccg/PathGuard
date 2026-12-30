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

/** 统一 IMU 传感来源：支持外置 JY61P（腰部/导盲杖）与 Android 移动端自带 9 轴 IMU 融合 */
enum class ImuSource : uint8_t {
    CaneExternalImu  = 0,  ///< 导盲杖内 JY61P (需考虑杖体倾斜安装角度补偿)
    AndroidPhoneImu  = 1,  ///< Android 平板/手机自带 IMU (ImuCollector.java -> phone_imu，9轴含磁力计)
    WaistExternalImu = 2   ///< 腰部佩戴 JY61P（推荐主模式：用于深度学习步态模型与高频主航向估计）
};

/** 室内双 IMU 融合运行模式（外置 JY61P + Android 自带 IMU 实时融合与断连互备） */
enum class DualImuFusionMode : uint8_t {
    Jy61pOnly          = 0,  ///< 仅外置 JY61P 在线
    AndroidImuFallback = 1,  ///< 外置 JY61P 断流，无缝切至 Android 自带 IMU 兜底续跑
    DualImuFused       = 2,  ///< 双 IMU 均在线：JY61P 高频抗磁干扰 + Android 9轴无漂移航向锚定
    BothUnavailable    = 3   ///< 双源均断流：触发安全暂停（nav_paused=true）
};

/** 室内外定位融合环境状态机（带滞回防抖，避免出入口反复跳变） */
enum class NavigationEnvironmentMode : uint8_t {
    Indoor     = 0,  ///< 室内精导模式：以 MCL-PDR + 地图/雷达为绝对主源
    Transition = 1,  ///< 建筑出入口过渡区：室内 MCL-PDR 与室外高德平滑加权交接
    Outdoor    = 2   ///< 室外模式：以高德 AMap 定位 + 步态航位平滑插值为主源
};

/** 地理经纬度坐标（与高德 Android SDK AMapLocation 一致，中国区默认 GCJ-02） */
struct GeoPoint {
    double lat_deg{0.0};
    double lon_deg{0.0};
};

/** 来自队友 Android 端 AmapPanel.java 的高德定位样本 */
struct AmapLocationSample {
    uint64_t timestamp_ms{0};
    double lat_deg{0.0};
    double lon_deg{0.0};
    double accuracy_m{999.0};    ///< 高德定位精度半径（米）；室外 GPS 常 3~12m，室内常 >25m
    double bearing_deg{0.0};     ///< 运动方位角（度，正北为 0°，顺时针为正）
    double speed_m_s{0.0};       ///< 地面速度（m/s）
    int location_type{0};        ///< 高德类型：1=GPS, 5=WiFi, 6=基站, 4=缓存, 2=上次
    int error_code{0};           ///< 0 表示高德定位成功
    bool valid{false};
    std::string address;         ///< 可选中文街道地址文本
};

/** 室内 2D 栅格地图 {W} 与地理坐标系 (GCJ-02) 的锚定标定参数 */
struct GeoAnchorConfig {
    bool enabled{false};
    double anchor_map_x_m{0.0};      ///< 锚点在室内地图 {W} 中的 X 坐标（米）
    double anchor_map_y_m{0.0};      ///< 锚点在室内地图 {W} 中的 Y 坐标（米）
    double anchor_lat_deg{0.0};      ///< 锚点对应的地理纬度（度）
    double anchor_lon_deg{0.0};      ///< 锚点对应的地理经度（度）
    double map_x_azimuth_deg{90.0};  ///< 室内地图 +X 轴对应的正北顺时针方位角（90°=+X朝正东，0°=+X朝正北）
};

/** 建筑出入口地理门户：用于室内外平滑过渡与室外进室内自动初始化 MCL-PDR */
struct EntrancePortal {
    std::string id;
    std::string name;
    double x_m{0.0};                 ///< 出入口中心在室内地图 {W} 中的 X（米）
    double y_m{0.0};                 ///< 出入口中心在室内地图 {W} 中的 Y（米）
    double radius_m{2.5};            ///< 过渡区半径（米）
    double inward_yaw_rad{0.0};      ///< 从室外步入室内的默认朝向（地图 {W} 逆时针弧度）
};

/** 双 IMU 融合实时诊断信息（供 Qt 大屏仪表盘监控） */
struct DualImuDiagnostics {
    DualImuFusionMode mode{DualImuFusionMode::Jy61pOnly};
    bool jy61p_online{false};
    bool android_imu_online{false};
    bool magnetic_disturbance_detected{false};  ///< true 表示检测到铁门/电梯等磁干扰，已自动隔离安卓磁航向
    double heading_innovation_deg{0.0};         ///< 安卓对齐航向与 JY61P 航向的瞬时残差（度）
    double android_heading_weight{0.0};         ///< 当前帧实际采用的安卓航向融合权重 [0, 1]
    double android_map_yaw_deg{0.0};            ///< 经符号修正与初始对齐后的安卓地图航向（度）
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
    double azimuth_deg{0.0}; ///< 雷达目标相对法线的水平偏角（deg，右正左负；契约 02 `"ang"`，范围 -28~+28，无障碍时为 0）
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
    // v2.4 室内双 IMU 融合诊断字段（外置 JY61P + Android 自带 IMU）
    DualImuDiagnostics dual_imu;
};

/** 室内 MCL-PDR × 室外高德 AMap 融合输出（统一推送至 Qt 大屏与 Android 端） */
struct FusedNavigationPose {
    NavigationEnvironmentMode env_mode{NavigationEnvironmentMode::Indoor};
    bool env_mode_switched{false};       ///< 本帧是否刚刚完成室内外模式切换
    double indoor_blend_weight{1.0};     ///< 室内 MCL-PDR 权重 [0.0=纯室外, 1.0=纯室内]
    PoseEstimate map_pose;               ///< 统一地图坐标系 {W} 位姿（米/弧度，室内精导与过渡区主坐标）
    GeoPoint geo_pose;                   ///< 同步映射的地理经纬度（供 Android 高德地图同步显示室内外连续轨迹）
    double geo_accuracy_m{0.15};         ///< 当前融合定位综合精度估计（米）
    bool amap_valid{false};              ///< 本帧高德信号是否有效
    bool indoor_reseeded_from_amap{false};  ///< 室外步入建筑入口时是否触发了室内 MCL-PDR 自动初始化
    bool geo_consistency_warning{false}; ///< 室内高德与 MCL-PDR 持续大幅偏离时的只读告警（不强拉室内精度）
    std::string active_portal_name;      ///< 当前所处建筑出入口名称（若在过渡区）
    std::string mode_hint_tts;           ///< 模式切换时生成的自然语言播报提示
    DualImuDiagnostics dual_imu;         ///< 附带室内双 IMU 融合状态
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
    std::optional<size_t> next_waypoint_index;
    double next_waypoint_dist_m{0.0};
    double next_heading_error_rad{0.0};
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
    uint64_t temporal_obs_ttl_ms{5000};
    double temporal_obs_cluster_radius_m{0.40};  ///< 临时障碍聚类合并半径（米）：避免雷达碎片把走廊堵死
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
    // v2.4 室内双 IMU 融合配置（JY61P + Android ImuCollector phone_imu）
    bool enable_dual_imu_fusion{true};
    bool android_yaw_clockwise{true};            ///< Android SensorManager.getOrientation() 方位角为顺时针为正，需取反对齐 ROS 逆时针
    uint64_t imu_dropout_timeout_ms{350};        ///< 单路 IMU 超过该时长无新帧则自动降级/互备
    double dual_imu_android_inc_weight{0.25};    ///< 双源洁净时安卓航向增量的互补权重 [0, 0.5]
    double dual_imu_max_yaw_rate_diff_deg_s{18.0};   ///< 双 IMU 角速度差门限：超过即判磁干扰/甩手
    double dual_imu_max_heading_innovation_deg{16.0}; ///< 安卓绝对航向残差门限：超过即隔离磁干扰
    uint64_t dual_imu_mag_cooldown_ms{1500};     ///< 检出磁干扰后的隔离冷却时长（毫秒）
    // v2.4 室内外融合（MCL-PDR × 高德 AMap）滞回切换配置
    double outdoor_enter_accuracy_m{12.0};       ///< 高德精度 <=12m 且处于室外/出口，计入切室外证据
    double indoor_enter_accuracy_m{25.0};        ///< 高德精度 >=25m 或进入室内区域，计入切室内证据
    int env_switch_confirm_frames{3};            ///< 连续满足帧数后才完成室内外切换，杜绝门窗处乒乓抖动
    uint64_t amap_timeout_ms{6000};              ///< 高德定位超时阈值（默认 2s 周期，3 周期无新包判失效）
};

}  // namespace pathguard
