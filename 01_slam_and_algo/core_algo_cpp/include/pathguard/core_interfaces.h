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
    virtual PoseEstimate currentPose() const = 0;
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

}  // namespace pathguard