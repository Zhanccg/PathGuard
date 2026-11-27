/**
 * @file CanePdrEngine.cpp
 * @brief 导盲杖姿态解耦 + Butterworth 步态 PDR + 地图匹配纠偏骨架实现 (成员 B 负责完善)
 */

#include <cmath>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class CanePdrEngine final : public ILocalizationEngine {
public:
    explicit CanePdrEngine(const AlgorithmConfig& cfg) : config_(cfg) {}

    void resetAndCalibrate(double start_x_m, double start_y_m,
                           double init_map_yaw_rad,
                           double current_jy61p_yaw_deg) override {
        pose_ = PoseEstimate{};
        pose_.x_m = start_x_m;
        pose_.y_m = start_y_m;
        pose_.walk_yaw_rad = init_map_yaw_rad;
        pose_.cane_yaw_rad = init_map_yaw_rad;
        yaw_offset_rad_ = WrapToPi(init_map_yaw_rad - DegToRad(current_jy61p_yaw_deg));
    }

    void updateConfig(const AlgorithmConfig& config) override { config_ = config; }

    LocalizationOutput update(const CaneImuRadarSample& sample,
                              const IGridMapEngine& map) override {
        LocalizationOutput out{};
        pose_.cane_pitch_deg = sample.pitch_deg;
        pose_.cane_yaw_rad = WrapToPi(DegToRad(sample.yaw_deg) + yaw_offset_rad_);

        // TODO(成员 B): 1. 左右扫杖极值包络提取人体真实主航向 walk_yaw_rad
        pose_.walk_yaw_rad = pose_.cane_yaw_rad;

        // TODO(成员 B): 2. 二阶 Butterworth 低通滤波 + 波峰波谷步态检测 + Weinberg 步长递推 + 地图防穿墙纠偏
        const double raw_mag = std::sqrt(sample.ax_g * sample.ax_g +
                                         sample.ay_g * sample.ay_g +
                                         sample.az_g * sample.az_g) - 1.0;
        out.filtered_accel_mag_g = raw_mag;

        // 3. 毫米波雷达俯仰补偿与突发动态障碍物空间投影判别
        const double tilt_diff_deg = sample.pitch_deg + config_.radar_mount_pitch_offset_deg;
        if (sample.radar_state > 0 && sample.radar_dist_cm < 900 && std::abs(tilt_diff_deg) <= 25.0) {
            const double horiz_m = (sample.radar_dist_cm / 100.0) * std::cos(DegToRad(tilt_diff_deg));
            out.radar_horiz_dist_m = horiz_m;
            const double map_wall_m = map.raycastStaticWallDist(
                Point2M{pose_.x_m, pose_.y_m}, pose_.cane_yaw_rad);
            if (horiz_m <= config_.dynamic_obs_trigger_dist_m && horiz_m < map_wall_m - 0.45) {
                out.detected_dynamic_obstacle = DetectedObstacle{
                    pose_.x_m + horiz_m * std::cos(pose_.cane_yaw_rad),
                    pose_.y_m + horiz_m * std::sin(pose_.cane_yaw_rad),
                    horiz_m,
                    1.0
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
    return std::make_unique<CanePdrEngine>(cfg);
}

}  // namespace pathguard
