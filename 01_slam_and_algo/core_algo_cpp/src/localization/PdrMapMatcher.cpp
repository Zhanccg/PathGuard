#include <cmath>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class PdrMapMatcher final : public ILocalizationEngine {
public:
    explicit PdrMapMatcher(const AlgorithmConfig& cfg) : config_(cfg) {}

    void resetAndCalibrate(double start_x_m, double start_y_m,
                           double init_map_yaw_rad, double current_raw_yaw_deg) override {
        pose_ = PoseEstimate{};
        pose_.x_m = start_x_m;
        pose_.y_m = start_y_m;
        pose_.walk_yaw_rad = init_map_yaw_rad;
        pose_.sensor_yaw_rad = init_map_yaw_rad;
        yaw_offset_rad_ = WrapToPi(init_map_yaw_rad - DegToRad(current_raw_yaw_deg));
    }

    void updateConfig(const AlgorithmConfig& config) override { config_ = config; }

    LocalizationOutput update(const ImuSample& imu,
                              const RadarSample& radar,
                              const IGridMapEngine& map) override {
        LocalizationOutput out{};
        pose_.pitch_deg = imu.pitch_deg;
        pose_.sensor_yaw_rad = WrapToPi(DegToRad(imu.yaw_deg) + yaw_offset_rad_);
        pose_.walk_yaw_rad = pose_.sensor_yaw_rad;

        // TODO(成员 1): 实现步态波峰检测 + Weinberg 步长估计 + 穿墙拉回 Map Matching
        out.filtered_accel_mag_g = std::sqrt(imu.ax_g * imu.ax_g +
                                             imu.ay_g * imu.ay_g +
                                             imu.az_g * imu.az_g) - 1.0;

        // 核心逻辑：雷达距离 -> 地图临时障碍物投影
        if (radar.state > 0 && radar.dist_cm < 900) {
            double horiz_m = radar.dist_cm / 100.0;
            if (imu.source == ImuSource::CaneExternalImu) {
                const double tilt_diff = imu.pitch_deg + config_.radar_mount_pitch_offset_deg;
                if (std::abs(tilt_diff) > 25.0) {
                    out.pose = pose_;
                    return out;
                }
                horiz_m *= std::cos(DegToRad(tilt_diff));
            }
            out.radar_horiz_dist_m = horiz_m;
            const double wall_dist = map.raycastStaticWallDist(
                Point2M{pose_.x_m, pose_.y_m}, pose_.sensor_yaw_rad);
            if (horiz_m <= config_.dynamic_obs_trigger_dist_m && horiz_m < wall_dist - 0.45) {
                out.detected_dynamic_obstacle = DetectedObstacle{
                    pose_.x_m + horiz_m * std::cos(pose_.sensor_yaw_rad),
                    pose_.y_m + horiz_m * std::sin(pose_.sensor_yaw_rad),
                    horiz_m
                };
            }
        }
        out.pose = pose_;
        return out;
    }

    PoseEstimate currentPose() const override { return pose_; }

private:
    AlgorithmConfig config_;
    PoseEstimate pose_;
    double yaw_offset_rad_{0.0};
};

std::unique_ptr<ILocalizationEngine> CreateLocalizationEngine(const AlgorithmConfig& cfg) {
    return std::make_unique<PdrMapMatcher>(cfg);
}

}  // namespace pathguard