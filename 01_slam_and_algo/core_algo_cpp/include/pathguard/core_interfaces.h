#pragma once
/**
 * @file core_interfaces.h
 * @brief 成员 1 (核心算法) 暴露给 成员 3 (Qt 大屏与数据中转中心) 的标准接口
 */

#include <memory>
#include <string>
#include <vector>
#include "pathguard/core_types.h"

namespace pathguard {

class IGridMapEngine {
public:
    virtual ~IGridMapEngine() = default;
    virtual bool loadFromYaml(const std::string& yaml_file_path, const AlgorithmConfig& config) = 0;
    virtual MapMetaInfo metaInfo() const = 0;
    virtual GridIndex worldToGrid(double x_m, double y_m) const = 0;
    virtual Point2M gridToWorld(int col, int row) const = 0;
    virtual bool isTraversable(double x_m, double y_m) const = 0;
    virtual double traversalPenaltyCost(int col, int row) const = 0;
    virtual bool isSegmentCollisionFree(Point2M from, Point2M to, bool check_temporal_obs = true) const = 0;
    virtual double raycastStaticWallDist(Point2M origin, double angle_rad, double max_range_m = 6.0) const = 0;
    virtual Point2M snapToNearestSafePoint(Point2M raw_pos) const = 0;
    virtual void upsertTemporalObstacle(double x_m, double y_m, uint64_t now_ms) = 0;
    virtual void decayTemporalObstacles(uint64_t now_ms) = 0;
    virtual void clearTemporalObstacles() = 0;
    virtual std::vector<DetectedObstacle> activeTemporalObstacles() const = 0;
    virtual const std::vector<uint8_t>& rawStaticPixels() const = 0;
};

class ILocalizationEngine {
public:
    virtual ~ILocalizationEngine() = default;
    virtual void resetAndCalibrate(double start_x_m, double start_y_m,
                                   double init_map_yaw_rad, double current_raw_yaw_deg) = 0;
    virtual void updateConfig(const AlgorithmConfig& config) = 0;
    virtual LocalizationOutput update(const ImuSample& imu,
                                      const RadarSample& radar,
                                      const IGridMapEngine& map) = 0;
    /** 深度学习步态模型驱动更新接口（需配置 step_source = StepInputSource::DeepLearningGait） */
    virtual LocalizationOutput updateWithGait(const ImuSample& imu,
                                              const RadarSample& radar,
                                              const GaitModelOutput& gait,
                                              const IGridMapEngine& map) = 0;
    /** 异步喂入 Android 移动端 ImuCollector 上报的 phone_imu（WebSocket :9001, 50Hz），供双 IMU 融合与断连互备 */
    virtual void feedAndroidImu(const ImuSample& android_imu) = 0;
    /** 室内双 IMU 融合主入口：支持 JY61P + Android 9轴 IMU 互补融合、磁干扰隔离、单源断连无感切换与深度学习步态驱动 */
    virtual LocalizationOutput updateWithDualImu(const std::optional<ImuSample>& jy61p_imu,
                                                 const std::optional<ImuSample>& android_imu,
                                                 const RadarSample& radar,
                                                 const std::optional<GaitModelOutput>& gait,
                                                 const IGridMapEngine& map) = 0;
    virtual DualImuDiagnostics dualImuDiagnostics() const = 0;
    virtual PoseEstimate currentPose() const = 0;
};

/**
 * @brief 室内 MCL-PDR × 室外高德地图 (AMapLocation) 融合与出入口无缝切换引擎
 * @note 100% 兼容队友 PathGuard-Android AmapPanel.java 的高德定位输出，不修改队友代码。
 */
class IIndoorOutdoorFusionEngine {
public:
    virtual ~IIndoorOutdoorFusionEngine() = default;
    virtual void setGeoAnchor(const GeoAnchorConfig& anchor) = 0;
    virtual void clearEntrancePortals() = 0;
    virtual void addEntrancePortal(const EntrancePortal& portal) = 0;
    virtual void setManualModeOverride(std::optional<NavigationEnvironmentMode> mode) = 0;
    virtual void reset(NavigationEnvironmentMode initial_mode = NavigationEnvironmentMode::Indoor) = 0;

    /** 地理坐标 (GCJ-02 经纬度) <-> 室内 2D 地图右手坐标系 {W} (米) 双向精确换算 */
    virtual Point2M geoToIndoorMap(double lat_deg, double lon_deg) const = 0;
    virtual GeoPoint indoorMapToGeo(double x_m, double y_m) const = 0;

    /**
     * @brief 融合单帧室内 MCL-PDR 输出与可选的高德室外定位样本
     * @param indoor_engine_for_reseed 若非空，当用户从室外步入建筑出入口切入室内时，自动用入口位姿初始化室内 MCL-PDR
     */
    virtual FusedNavigationPose update(const LocalizationOutput& indoor_loc,
                                       const std::optional<AmapLocationSample>& amap_loc,
                                       const IGridMapEngine& map,
                                       ILocalizationEngine* indoor_engine_for_reseed = nullptr) = 0;
    virtual FusedNavigationPose currentState() const = 0;
};

class IPathPlanner {
public:
    virtual ~IPathPlanner() = default;
    virtual NavPlanResult plan(const PoseEstimate& start_pose,
                               Point2M goal_pos,
                               const IGridMapEngine& map,
                               bool is_replan = false) = 0;
    virtual bool shouldReplan(const PoseEstimate& current_pose,
                              const std::vector<Point2M>& current_waypoints,
                              const IGridMapEngine& map) const = 0;
    virtual GuidanceOutput computeGuidance(const PoseEstimate& current_pose,
                                           const std::vector<Point2M>& current_waypoints,
                                           double front_radar_horiz_dist_m) = 0;
};

std::unique_ptr<IGridMapEngine> CreateGridMapEngine();
std::unique_ptr<ILocalizationEngine> CreateLocalizationEngine(const AlgorithmConfig& cfg);
std::unique_ptr<IPathPlanner> CreatePathPlanner(const AlgorithmConfig& cfg);
std::unique_ptr<IIndoorOutdoorFusionEngine> CreateIndoorOutdoorFusionEngine(
    const GeoAnchorConfig& anchor, const AlgorithmConfig& cfg);

}  // namespace pathguard