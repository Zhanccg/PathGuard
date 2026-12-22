#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>
#include "pathguard/core_interfaces.h"

namespace pathguard {

namespace {

/** Exact WGS-84 / GCJ-02 local tangent-plane meters-per-degree conversion at latitude lat_deg. */
void MetersPerDegreeAtLat(double lat_deg, double& m_per_deg_lat, double& m_per_deg_lon) {
    const double lat_rad = DegToRad(lat_deg);
    m_per_deg_lat = 111132.92 - 559.82 * std::cos(2.0 * lat_rad) + 1.175 * std::cos(4.0 * lat_rad);
    m_per_deg_lon = 111412.84 * std::cos(lat_rad) - 93.5 * std::cos(3.0 * lat_rad);
    m_per_deg_lon = std::max(1000.0, m_per_deg_lon);
}

bool IsAmapFixUsable(const std::optional<AmapLocationSample>& amap) {
    if (!amap.has_value()) return false;
    if (!amap->valid || amap->error_code != 0) return false;
    if (!std::isfinite(amap->lat_deg) || !std::isfinite(amap->lon_deg)) return false;
    if (std::abs(amap->lat_deg) < 1e-6 && std::abs(amap->lon_deg) < 1e-6) return false;
    if (!std::isfinite(amap->accuracy_m) || amap->accuracy_m <= 0.0 || amap->accuracy_m > 500.0) {
        return false;
    }
    return true;
}

}  // namespace

/**
 * @brief 室内 MCL-PDR × 室外高德地图 (AMapLocation) 融合与出入口无缝切换引擎
 *
 * 核心机制：
 *   1. 地理锚点 ENU 局部切平面双向精确换算（建筑级尺度亚毫米级往返精度）。
 *   2. 三态滞回状态机（Indoor <-> Transition <-> Outdoor），综合高德精度、定位类型、建筑出入口门户、
 *      地图可通行区与雷达室内封闭特征，需连续多帧确认才完成切换，彻底杜绝门窗处乒乓抖动。
 *   3. 过渡区逆方差平滑加权融合，消除切模瞬间的坐标跳变。
 *   4. 室外步入建筑出入口切入室内时，自动用安全入口位姿初始化室内 MCL-PDR，实现零人工标定无缝入室。
 *   5. 室外模式在 2s 间隔的高德定位点之间叠加 50Hz 步态航位增量，输出平滑高帧率轨迹；
 *      室内模式严格屏蔽 25~150m 粗精度室内高德信号，绝不拉偏厘米~分米级 MCL-PDR 定位。
 */
class IndoorOutdoorFusion final : public IIndoorOutdoorFusionEngine {
public:
    IndoorOutdoorFusion(const GeoAnchorConfig& anchor, const AlgorithmConfig& cfg)
        : anchor_(anchor), config_(cfg) {
        reset(NavigationEnvironmentMode::Indoor);
    }

    void setGeoAnchor(const GeoAnchorConfig& anchor) override {
        anchor_ = anchor;
    }

    void clearEntrancePortals() override {
        portals_.clear();
    }

    void addEntrancePortal(const EntrancePortal& portal) override {
        portals_.push_back(portal);
    }

    void setManualModeOverride(std::optional<NavigationEnvironmentMode> mode) override {
        manual_override_ = mode;
    }

    void reset(NavigationEnvironmentMode initial_mode) override {
        state_ = FusedNavigationPose{};
        state_.env_mode = initial_mode;
        state_.indoor_blend_weight = (initial_mode == NavigationEnvironmentMode::Outdoor) ? 0.0 : 1.0;
        mode_ = initial_mode;
        last_committed_mode_ = (initial_mode == NavigationEnvironmentMode::Outdoor)
            ? NavigationEnvironmentMode::Outdoor
            : NavigationEnvironmentMode::Indoor;
        to_outdoor_streak_ = 0;
        to_indoor_streak_ = 0;
        geo_warn_streak_ = 0;
        has_last_pdr_pose_ = false;
        last_pdr_pose_ = PoseEstimate{};
        has_outdoor_filter_ = false;
        outdoor_x_m_ = 0.0;
        outdoor_y_m_ = 0.0;
        outdoor_var_m2_ = 16.0;
        has_last_amap_ = false;
        last_amap_ts_ms_ = 0;
        last_amap_sample_ = AmapLocationSample{};
    }

    Point2M geoToIndoorMap(double lat_deg, double lon_deg) const override {
        if (!anchor_.enabled) {
            return Point2M{0.0, 0.0};
        }
        double m_lat = 111132.92;
        double m_lon = 111412.84;
        MetersPerDegreeAtLat(anchor_.anchor_lat_deg, m_lat, m_lon);

        const double dN = (lat_deg - anchor_.anchor_lat_deg) * m_lat;
        const double dE = (lon_deg - anchor_.anchor_lon_deg) * m_lon;
        const double az = DegToRad(anchor_.map_x_azimuth_deg);
        const double s = std::sin(az);
        const double c = std::cos(az);

        const double dx = dE * s + dN * c;
        const double dy = -dE * c + dN * s;
        return Point2M{anchor_.anchor_map_x_m + dx, anchor_.anchor_map_y_m + dy};
    }

    GeoPoint indoorMapToGeo(double x_m, double y_m) const override {
        if (!anchor_.enabled) {
            return GeoPoint{0.0, 0.0};
        }
        double m_lat = 111132.92;
        double m_lon = 111412.84;
        MetersPerDegreeAtLat(anchor_.anchor_lat_deg, m_lat, m_lon);

        const double dx = x_m - anchor_.anchor_map_x_m;
        const double dy = y_m - anchor_.anchor_map_y_m;
        const double az = DegToRad(anchor_.map_x_azimuth_deg);
        const double s = std::sin(az);
        const double c = std::cos(az);

        const double dE = dx * s - dy * c;
        const double dN = dx * c + dy * s;
        return GeoPoint{
            anchor_.anchor_lat_deg + dN / m_lat,
            anchor_.anchor_lon_deg + dE / m_lon
        };
    }

    FusedNavigationPose update(const LocalizationOutput& indoor_loc,
                               const std::optional<AmapLocationSample>& amap_loc,
                               const IGridMapEngine& map,
                               ILocalizationEngine* indoor_engine_for_reseed) override {
        FusedNavigationPose out{};
        out.dual_imu = indoor_loc.dual_imu;

        // 1. Track AMap fix freshness and project to indoor map frame {W}
        const bool new_amap = IsAmapFixUsable(amap_loc);
        if (new_amap) {
            last_amap_sample_ = *amap_loc;
            last_amap_ts_ms_ = amap_loc->timestamp_ms;
            has_last_amap_ = true;
        }
        const bool amap_usable = anchor_.enabled && has_last_amap_ &&
            (!amap_loc.has_value() ||
             amap_loc->timestamp_ms <= last_amap_ts_ms_ + config_.amap_timeout_ms);
        out.amap_valid = amap_usable;

        Point2M amap_pt{indoor_loc.pose.x_m, indoor_loc.pose.y_m};
        double amap_acc_m = 999.0;
        int amap_type = 0;
        if (amap_usable) {
            amap_pt = geoToIndoorMap(last_amap_sample_.lat_deg, last_amap_sample_.lon_deg);
            amap_acc_m = std::clamp(last_amap_sample_.accuracy_m, 2.0, 200.0);
            amap_type = last_amap_sample_.location_type;
        }

        // 2. Compute step displacement from indoor PDR (used to smooth 50Hz outdoor motion between 2s AMap fixes)
        double step_dx = 0.0;
        double step_dy = 0.0;
        if (has_last_pdr_pose_ && indoor_loc.step_detected) {
            step_dx = indoor_loc.pose.x_m - last_pdr_pose_.x_m;
            step_dy = indoor_loc.pose.y_m - last_pdr_pose_.y_m;
            const double step_dist = std::hypot(step_dx, step_dy);
            if (step_dist > 1.2) {
                // Guard against jumps from external resetAndCalibrate()
                step_dx = 0.0;
                step_dy = 0.0;
            }
        }
        last_pdr_pose_ = indoor_loc.pose;
        has_last_pdr_pose_ = true;

        // 3. Update outdoor 2D Kalman-smoothed position estimate whenever AMap is usable
        if (amap_usable) {
            if (!has_outdoor_filter_) {
                outdoor_x_m_ = amap_pt.x_m;
                outdoor_y_m_ = amap_pt.y_m;
                outdoor_var_m2_ = amap_acc_m * amap_acc_m;
                has_outdoor_filter_ = true;
            } else {
                // Propagate outdoor estimate smoothly on every detected step
                if (indoor_loc.step_detected) {
                    outdoor_x_m_ += step_dx;
                    outdoor_y_m_ += step_dy;
                    outdoor_var_m2_ = std::min(400.0, outdoor_var_m2_ + 0.12 * 0.12);
                }
                // Incorporate fresh AMap measurement with inverse-variance Kalman gain
                if (new_amap) {
                    const double r_var = amap_acc_m * amap_acc_m;
                    const double k_gain = outdoor_var_m2_ / (outdoor_var_m2_ + r_var);
                    outdoor_x_m_ += k_gain * (amap_pt.x_m - outdoor_x_m_);
                    outdoor_y_m_ += k_gain * (amap_pt.y_m - outdoor_y_m_);
                    outdoor_var_m2_ = std::max(1.5, (1.0 - k_gain) * outdoor_var_m2_);
                }
            }
        }

        // 4. Find nearest entrance portal
        const Point2M ref_pt = (mode_ == NavigationEnvironmentMode::Outdoor && has_outdoor_filter_)
            ? Point2M{outdoor_x_m_, outdoor_y_m_}
            : Point2M{indoor_loc.pose.x_m, indoor_loc.pose.y_m};
        const EntrancePortal* nearest_portal = nullptr;
        double nearest_portal_dist = std::numeric_limits<double>::infinity();
        for (const auto& portal : portals_) {
            const double d = std::hypot(ref_pt.x_m - portal.x_m, ref_pt.y_m - portal.y_m);
            if (d < nearest_portal_dist) {
                nearest_portal_dist = d;
                nearest_portal = &portal;
            }
        }

        const bool near_portal_indoor = (nearest_portal != nullptr) &&
            (nearest_portal_dist <= nearest_portal->radius_m);
        const bool near_portal_outdoor = (nearest_portal != nullptr) &&
            (nearest_portal_dist <= nearest_portal->radius_m + std::min(amap_acc_m, 6.0));
        if (nearest_portal != nullptr && (near_portal_indoor || near_portal_outdoor)) {
            out.active_portal_name = nearest_portal->name;
        }

        // 5. Environment classification & hysteresis state machine
        const NavigationEnvironmentMode prev_mode = mode_;
        const int confirm_n = std::max(1, config_.env_switch_confirm_frames);

        if (manual_override_.has_value()) {
            mode_ = *manual_override_;
            if (mode_ != NavigationEnvironmentMode::Transition) {
                last_committed_mode_ = mode_;
            }
            to_outdoor_streak_ = 0;
            to_indoor_streak_ = 0;
        } else if (anchor_.enabled) {
            const bool amap_outside_map = amap_usable && !map.isTraversable(amap_pt.x_m, amap_pt.y_m);
            const bool amap_inside_map = amap_usable && map.isTraversable(amap_pt.x_m, amap_pt.y_m);
            const bool strong_outdoor_gps = amap_usable &&
                (amap_acc_m <= config_.outdoor_enter_accuracy_m) &&
                (amap_type == 1 || amap_outside_map);
            const bool radar_enclosure =
                (indoor_loc.radar_validity == RadarValidity::ValidObstacle) &&
                (indoor_loc.radar_horiz_dist_m <= 4.0);
            const bool strong_indoor_signal = !amap_usable ||
                (amap_acc_m >= config_.indoor_enter_accuracy_m) ||
                (amap_type != 1 && amap_inside_map);

            if (mode_ == NavigationEnvironmentMode::Indoor) {
                if (strong_outdoor_gps && (near_portal_indoor || amap_outside_map)) {
                    if (new_amap) {
                        to_outdoor_streak_ += 1;
                    }
                    if (near_portal_indoor && to_outdoor_streak_ >= 1) {
                        mode_ = NavigationEnvironmentMode::Transition;
                    }
                    if (to_outdoor_streak_ >= confirm_n && amap_outside_map) {
                        mode_ = NavigationEnvironmentMode::Outdoor;
                        last_committed_mode_ = NavigationEnvironmentMode::Outdoor;
                        to_outdoor_streak_ = 0;
                    }
                } else if (new_amap) {
                    to_outdoor_streak_ = 0;
                }
            } else if (mode_ == NavigationEnvironmentMode::Outdoor) {
                const bool entering_building =
                    (amap_inside_map && (near_portal_outdoor || strong_indoor_signal)) ||
                    (near_portal_outdoor && strong_indoor_signal) ||
                    (near_portal_outdoor && radar_enclosure && !strong_outdoor_gps);
                if (entering_building) {
                    if (new_amap || indoor_loc.step_detected || radar_enclosure) {
                        to_indoor_streak_ += 1;
                    }
                    if (near_portal_outdoor && to_indoor_streak_ >= 1) {
                        mode_ = NavigationEnvironmentMode::Transition;
                    }
                    if (to_indoor_streak_ >= confirm_n) {
                        mode_ = NavigationEnvironmentMode::Indoor;
                        to_indoor_streak_ = 0;
                    }
                } else if (new_amap) {
                    to_indoor_streak_ = 0;
                }
            } else {
                // Transition state: decide direction cleanly with hysteresis
                if (last_committed_mode_ == NavigationEnvironmentMode::Indoor) {
                    if (strong_outdoor_gps && amap_outside_map) {
                        if (new_amap) to_outdoor_streak_ += 1;
                        to_indoor_streak_ = 0;
                        if (to_outdoor_streak_ >= confirm_n) {
                            mode_ = NavigationEnvironmentMode::Outdoor;
                            last_committed_mode_ = NavigationEnvironmentMode::Outdoor;
                            to_outdoor_streak_ = 0;
                        }
                    } else if (strong_indoor_signal || (!near_portal_indoor && !amap_outside_map)) {
                        to_indoor_streak_ += 1;
                        to_outdoor_streak_ = 0;
                        if (to_indoor_streak_ >= confirm_n) {
                            mode_ = NavigationEnvironmentMode::Indoor;
                            to_indoor_streak_ = 0;
                        }
                    }
                } else {
                    // Approaching indoor from outdoor
                    const bool reenter_evidence =
                        strong_indoor_signal || amap_inside_map || (radar_enclosure && !strong_outdoor_gps);
                    if (reenter_evidence) {
                        if (new_amap || indoor_loc.step_detected || (radar_enclosure && !strong_outdoor_gps)) {
                            to_indoor_streak_ += 1;
                        }
                        to_outdoor_streak_ = 0;
                        if (to_indoor_streak_ >= confirm_n) {
                            mode_ = NavigationEnvironmentMode::Indoor;
                            to_indoor_streak_ = 0;
                        }
                    } else if (strong_outdoor_gps && amap_outside_map && !near_portal_outdoor) {
                        if (new_amap) to_outdoor_streak_ += 1;
                        to_indoor_streak_ = 0;
                        if (to_outdoor_streak_ >= confirm_n) {
                            mode_ = NavigationEnvironmentMode::Outdoor;
                            to_outdoor_streak_ = 0;
                        }
                    }
                }
            }
        }

        // 6. Auto-reseed indoor MCL-PDR when committing Outdoor -> Indoor entry through entrance portal
        const bool entered_indoor_from_outdoor =
            (mode_ == NavigationEnvironmentMode::Indoor) &&
            (last_committed_mode_ == NavigationEnvironmentMode::Outdoor);

        if (entered_indoor_from_outdoor) {
            last_committed_mode_ = NavigationEnvironmentMode::Indoor;
            Point2M seed_pt = (nearest_portal != nullptr)
                ? Point2M{nearest_portal->x_m, nearest_portal->y_m}
                : amap_pt;
            if (!map.isTraversable(seed_pt.x_m, seed_pt.y_m)) {
                seed_pt = map.snapToNearestSafePoint(seed_pt);
            }
            const double seed_yaw = (nearest_portal != nullptr)
                ? nearest_portal->inward_yaw_rad
                : indoor_loc.pose.walk_yaw_rad;
            if (indoor_engine_for_reseed != nullptr) {
                indoor_engine_for_reseed->resetAndCalibrate(
                    seed_pt.x_m, seed_pt.y_m, seed_yaw, std::numeric_limits<double>::quiet_NaN());
                out.indoor_reseeded_from_amap = true;
            }
            out.map_pose = indoor_loc.pose;
            out.map_pose.x_m = seed_pt.x_m;
            out.map_pose.y_m = seed_pt.y_m;
            out.map_pose.walk_yaw_rad = seed_yaw;
            out.map_pose.sensor_yaw_rad = seed_yaw;
            last_pdr_pose_ = out.map_pose;
        }

        // 7. Compute fused output pose according to active environment mode
        out.env_mode = mode_;
        out.env_mode_switched = (mode_ != prev_mode);

        if (mode_ == NavigationEnvironmentMode::Indoor) {
            out.indoor_blend_weight = 1.0;
            if (!out.indoor_reseeded_from_amap) {
                out.map_pose = indoor_loc.pose;
            }
            out.geo_accuracy_m = std::max(0.08, indoor_loc.pose.pos_std_m);
            // Read-only indoor geo-consistency watchdog (NEVER drags indoor MCL-PDR accuracy!)
            if (amap_usable && amap_acc_m <= 15.0) {
                const double disc_m = std::hypot(
                    amap_pt.x_m - out.map_pose.x_m, amap_pt.y_m - out.map_pose.y_m);
                if (disc_m > std::max(3.0 * amap_acc_m, 12.0)) {
                    geo_warn_streak_ += 1;
                } else {
                    geo_warn_streak_ = 0;
                }
                out.geo_consistency_warning = (geo_warn_streak_ >= confirm_n);
            } else {
                geo_warn_streak_ = 0;
            }
            if (out.env_mode_switched) {
                out.mode_hint_tts = out.active_portal_name.empty()
                    ? "已进入室内，自动切换高精度室内避障定位模式"
                    : ("已通过" + out.active_portal_name + "进入室内，自动切换高精度避障定位");
            }
        } else if (mode_ == NavigationEnvironmentMode::Outdoor) {
            out.indoor_blend_weight = 0.0;
            out.map_pose = indoor_loc.pose;
            if (has_outdoor_filter_) {
                out.map_pose.x_m = outdoor_x_m_;
                out.map_pose.y_m = outdoor_y_m_;
                out.map_pose.pos_std_m = std::sqrt(std::max(1.0, outdoor_var_m2_));
                out.geo_accuracy_m = out.map_pose.pos_std_m;
            } else {
                out.geo_accuracy_m = amap_acc_m;
            }
            if (amap_usable && last_amap_sample_.speed_m_s >= 0.6) {
                const double amap_yaw_rad = WrapToPi(
                    DegToRad(anchor_.map_x_azimuth_deg - last_amap_sample_.bearing_deg));
                out.map_pose.walk_yaw_rad = amap_yaw_rad;
            }
            if (out.env_mode_switched) {
                out.mode_hint_tts = "已进入室外区域，自动切换高德室外地图定位模式";
            }
        } else {
            // Transition zone: smooth inverse-variance blend between indoor MCL-PDR and outdoor filter
            const double pdr_sigma = std::clamp(std::max(0.20, indoor_loc.pose.pos_std_m), 0.20, 3.0);
            const double out_sigma = has_outdoor_filter_
                ? std::clamp(std::sqrt(std::max(1.0, outdoor_var_m2_)), 2.0, 30.0)
                : 10.0;
            const double inv_pdr = 1.0 / (pdr_sigma * pdr_sigma);
            const double inv_out = 1.0 / (out_sigma * out_sigma);
            double w_in = inv_pdr / (inv_pdr + inv_out);
            // Modulate smoothly by confirmation progress so transition ramps cleanly across doorway
            if (last_committed_mode_ == NavigationEnvironmentMode::Indoor) {
                const double progress = static_cast<double>(to_outdoor_streak_) / static_cast<double>(confirm_n);
                w_in = std::clamp(w_in * (1.0 - 0.65 * progress), 0.15, 0.90);
            } else {
                const double progress = static_cast<double>(to_indoor_streak_) / static_cast<double>(confirm_n);
                w_in = std::clamp(0.20 + 0.70 * progress, 0.20, 0.90);
            }
            out.indoor_blend_weight = w_in;
            out.map_pose = indoor_loc.pose;
            if (has_outdoor_filter_) {
                out.map_pose.x_m = w_in * indoor_loc.pose.x_m + (1.0 - w_in) * outdoor_x_m_;
                out.map_pose.y_m = w_in * indoor_loc.pose.y_m + (1.0 - w_in) * outdoor_y_m_;
            }
            out.geo_accuracy_m = w_in * pdr_sigma + (1.0 - w_in) * out_sigma;
            if (out.env_mode_switched && !out.active_portal_name.empty()) {
                out.mode_hint_tts = "正在经过" + out.active_portal_name + "出入口，室内外定位平滑交接中";
            }
        }

        out.geo_pose = indoorMapToGeo(out.map_pose.x_m, out.map_pose.y_m);
        state_ = out;
        return out;
    }

    FusedNavigationPose currentState() const override { return state_; }

private:
    GeoAnchorConfig anchor_;
    AlgorithmConfig config_;
    std::vector<EntrancePortal> portals_;
    std::optional<NavigationEnvironmentMode> manual_override_;

    NavigationEnvironmentMode mode_{NavigationEnvironmentMode::Indoor};
    NavigationEnvironmentMode last_committed_mode_{NavigationEnvironmentMode::Indoor};
    int to_outdoor_streak_{0};
    int to_indoor_streak_{0};
    int geo_warn_streak_{0};

    bool has_last_pdr_pose_{false};
    PoseEstimate last_pdr_pose_{};
    bool has_outdoor_filter_{false};
    double outdoor_x_m_{0.0};
    double outdoor_y_m_{0.0};
    double outdoor_var_m2_{16.0};
    bool has_last_amap_{false};
    uint64_t last_amap_ts_ms_{0};
    AmapLocationSample last_amap_sample_{};
    FusedNavigationPose state_{};
};

std::unique_ptr<IIndoorOutdoorFusionEngine> CreateIndoorOutdoorFusionEngine(
    const GeoAnchorConfig& anchor, const AlgorithmConfig& cfg) {
    return std::make_unique<IndoorOutdoorFusion>(anchor, cfg);
}

}  // namespace pathguard
