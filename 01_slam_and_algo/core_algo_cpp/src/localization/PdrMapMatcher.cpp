#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>
#include <vector>
#include "pathguard/core_interfaces.h"

namespace pathguard {

namespace {

double DefaultStepLengthForActivity(GaitActivity act) {
    switch (act) {
        case GaitActivity::Walk:      return 0.62;
        case GaitActivity::SlowWalk:  return 0.48;
        case GaitActivity::ShortStep: return 0.34;
        case GaitActivity::StartStop: return 0.45;
        case GaitActivity::Turn:      return 0.0;
        case GaitActivity::Stop:      return 0.0;
        case GaitActivity::Shake:     return 0.0;
        default:                      return 0.55;
    }
}

struct Particle {
    double x_m{0.0};
    double y_m{0.0};
    double yaw_rad{0.0};
    double yaw_bias_rad_per_step{0.0};  ///< 隐式残余航向漂移率 (rad/step)
    double stride_scale{1.0};           ///< 个人步长自适应缩放系数 [0.78, 1.25]
    double weight{1.0};
    bool alive{true};
};

}  // namespace

/**
 * @brief PathGuard 室内最优定位引擎：ZUPT 陀螺零偏估计 + 地图约束 + 混合雷达墙距观测的自适应粒子滤波 (MCL-PDR)
 *
 * 五层抗漂移架构：
 *   1. ZUPT 静止零偏估计：静止时锁定航向并在线估计 JY61P 六轴残余 Z 轴零偏，消除静止漂移与慢速漂移。
 *   2. 严格单源步态接入：支持深度学习步态模型 (DeepLearningGait) 或传统波峰回退 (LegacyPeakDetector)，零重复计步。
 *   3. 自适应粒子滤波 (MCL-PDR)：每个粒子携带 (x, y, yaw, yaw_bias, stride_scale) 五维状态，
 *      过墙粒子即时淘汰，利用走廊几何与转角自动纠偏航向漂移与个人步长误差。
 *   4. 抗动态障碍物混合雷达观测：结合 raycastStaticWallDist 采用 p_hit + p_short + p_rand 混合似然，
 *      命中静态墙面时将纵向定位锁定至厘米~分米级，同时避免突发动态障碍物（行人）污染定位。
 *   5. 低方差系统重采样 + 墙体安全后验读出 + 绑架/全碰壁自动恢复。
 */
class PdrMapMatcher final : public ILocalizationEngine {
public:
    explicit PdrMapMatcher(const AlgorithmConfig& cfg)
        : config_(cfg), rng_(cfg.localization_rng_seed) {}

    void resetAndCalibrate(double start_x_m, double start_y_m,
                           double init_map_yaw_rad, double current_raw_yaw_deg) override {
        pose_ = PoseEstimate{};
        pose_.x_m = start_x_m;
        pose_.y_m = start_y_m;
        pose_.walk_yaw_rad = WrapToPi(init_map_yaw_rad);
        pose_.sensor_yaw_rad = WrapToPi(init_map_yaw_rad);
        pose_.pos_std_m = 0.0;
        pose_.yaw_std_deg = 0.0;
        pose_.estimated_stride_scale = 1.0;
        pose_.estimated_gyro_z_bias_deg_s = 0.0;
        pose_.localization_confidence = 1.0;

        yaw_offset_rad_ = WrapToPi(init_map_yaw_rad - DegToRad(current_raw_yaw_deg));
        prev_raw_yaw_deg_ = current_raw_yaw_deg;
        has_prev_imu_ = false;
        prev_imu_ts_ms_ = 0;

        gyro_z_bias_deg_s_ = 0.0;
        stationary_ms_ = 0;
        zupt_sample_count_ = 0;
        has_prev_acc_ = false;
        filtered_acc_ = 0.0;
        prev1_acc_ = 0.0;
        prev2_acc_ = 0.0;
        win_acc_max_ = 0.0;
        win_acc_min_ = 0.0;
        last_step_ts_ms_ = 0;
        has_last_step_ = false;
        last_radar_update_ms_ = 0;
        has_radar_update_ = false;
        accum_radar_dyaw_rad_ = 0.0;
        recent_turn_abs_rad_ = 0.0;

        rng_.seed(config_.localization_rng_seed);
        initParticlesAntithetic(start_x_m, start_y_m, WrapToPi(init_map_yaw_rad));
    }

    void updateConfig(const AlgorithmConfig& config) override {
        const bool need_reinit = (config.particle_count != config_.particle_count) &&
                                 config.enable_particle_filter;
        config_ = config;
        if (need_reinit) {
            initParticlesAntithetic(pose_.x_m, pose_.y_m, pose_.walk_yaw_rad);
        }
    }

    LocalizationOutput update(const ImuSample& imu,
                              const RadarSample& radar,
                              const IGridMapEngine& map) override {
        LocalizationOutput out{};
        const double dyaw_rad = updateOrientationAndZupt(imu, GaitActivity::Unknown, out);

        bool stepped = false;
        double step_len_m = 0.0;
        if (config_.step_source == StepInputSource::LegacyPeakDetector) {
            stepped = detectLegacyPeakStep(imu, step_len_m);
        }

        if (config_.enable_particle_filter) {
            propagateParticleYaw(dyaw_rad);
            if (stepped) {
                applyParticleStep(step_len_m, /*step_conf=*/0.75, map, out);
                pose_.step_count += 1;
                out.step_detected = true;
                last_step_ts_ms_ = imu.timestamp_ms;
                has_last_step_ = true;
            }
            processRadarAndMaybeUpdateParticles(imu, radar, map, stepped, out);
            if (stepped || out.radar_validity == RadarValidity::ValidObstacle) {
                extractPosteriorPose(map);
            }
        } else {
            if (stepped) {
                advanceSinglePointWithMapMatching(step_len_m, map);
                pose_.step_count += 1;
                out.step_detected = true;
                last_step_ts_ms_ = imu.timestamp_ms;
                has_last_step_ = true;
            }
            evaluateRadarMeasurement(imu, radar, map, out);
        }

        pose_.estimated_gyro_z_bias_deg_s = gyro_z_bias_deg_s_;
        out.pose = pose_;
        return out;
    }

    LocalizationOutput updateWithGait(const ImuSample& imu,
                                      const RadarSample& radar,
                                      const GaitModelOutput& gait,
                                      const IGridMapEngine& map) override {
        LocalizationOutput out{};
        out.current_activity = gait.activity;
        const double dyaw_rad = updateOrientationAndZupt(imu, gait.activity, out);

        if (!gait.stream_valid) {
            out.nav_paused = true;
            if (config_.enable_particle_filter) {
                propagateParticleYaw(dyaw_rad);
            }
            evaluateRadarMeasurement(imu, radar, map, out);
            pose_.estimated_gyro_z_bias_deg_s = gyro_z_bias_deg_s_;
            out.pose = pose_;
            return out;
        }

        bool stepped_forward = false;
        bool pivot_step = false;
        double step_len_m = 0.0;
        double step_conf = std::clamp(gait.confidence, 0.4, 1.0);

        if (config_.step_source == StepInputSource::DeepLearningGait) {
            if (gait.step_event &&
                gait.activity != GaitActivity::Stop &&
                gait.activity != GaitActivity::Shake) {
                if (gait.activity == GaitActivity::Turn) {
                    pivot_step = true;
                } else {
                    step_len_m = gait.estimated_step_length_m > 1e-6
                        ? gait.estimated_step_length_m
                        : DefaultStepLengthForActivity(gait.activity);
                    if (step_len_m > 1e-6) {
                        step_len_m = std::clamp(step_len_m, 0.20, 0.95);
                        stepped_forward = true;
                    } else {
                        pivot_step = true;
                    }
                }
            }
        } else {
            stepped_forward = detectLegacyPeakStep(imu, step_len_m);
            step_conf = 0.75;
        }

        const uint64_t step_ts = gait.timestamp_ms > 0 ? gait.timestamp_ms : imu.timestamp_ms;

        if (config_.enable_particle_filter) {
            propagateParticleYaw(dyaw_rad);
            if (stepped_forward) {
                applyParticleStep(step_len_m, step_conf, map, out);
                pose_.step_count += 1;
                out.step_detected = true;
                last_step_ts_ms_ = step_ts;
                has_last_step_ = true;
            } else if (pivot_step) {
                // In-place pivot step: record step count without advancing position
                pose_.step_count += 1;
                out.step_detected = true;
                last_step_ts_ms_ = step_ts;
                has_last_step_ = true;
            }
            processRadarAndMaybeUpdateParticles(imu, radar, map, stepped_forward, out);
            if (stepped_forward || out.radar_validity == RadarValidity::ValidObstacle) {
                extractPosteriorPose(map);
            }
        } else {
            if (stepped_forward) {
                advanceSinglePointWithMapMatching(step_len_m, map);
                pose_.step_count += 1;
                out.step_detected = true;
                last_step_ts_ms_ = step_ts;
                has_last_step_ = true;
            } else if (pivot_step) {
                pose_.step_count += 1;
                out.step_detected = true;
                last_step_ts_ms_ = step_ts;
                has_last_step_ = true;
            }
            evaluateRadarMeasurement(imu, radar, map, out);
        }

        pose_.estimated_gyro_z_bias_deg_s = gyro_z_bias_deg_s_;
        out.pose = pose_;
        return out;
    }

    PoseEstimate currentPose() const override { return pose_; }

private:
    void initParticlesAntithetic(double cx, double cy, double cyaw) {
        const int n = std::clamp(config_.particle_count, 32, 1024);
        particles_.assign(static_cast<size_t>(n), Particle{});

        std::normal_distribution<double> n_pos(0.0, std::max(0.0, config_.initial_pos_std_m));
        std::normal_distribution<double> n_yaw(0.0, DegToRad(std::max(0.0, config_.initial_yaw_std_deg)));
        std::normal_distribution<double> n_scale(0.0, std::max(0.005, config_.initial_stride_scale_std));
        const double init_bias_std = config_.enable_zupt_gyro_calibration ? 0.006 : 0.012;
        std::normal_distribution<double> n_bias(0.0, init_bias_std);

        const double w0 = 1.0 / static_cast<double>(n);
        for (int i = 0; i < n; i += 2) {
            const double dx = n_pos(rng_);
            const double dy = n_pos(rng_);
            const double dyaw = n_yaw(rng_);
            const double ds = n_scale(rng_);
            const double db = n_bias(rng_);

            particles_[static_cast<size_t>(i)] = Particle{
                cx + dx, cy + dy, WrapToPi(cyaw + dyaw),
                std::clamp(db, -0.05, 0.05),
                std::clamp(1.0 + ds, 0.80, 1.22),
                w0, true
            };
            if (i + 1 < n) {
                particles_[static_cast<size_t>(i + 1)] = Particle{
                    cx - dx, cy - dy, WrapToPi(cyaw - dyaw),
                    std::clamp(-db, -0.05, 0.05),
                    std::clamp(1.0 - ds, 0.80, 1.22),
                    w0, true
                };
            }
        }
    }

    /**
     * @brief Differential yaw tracking + ZUPT stationary gyro-Z bias estimation.
     * @return Bias-compensated yaw increment (rad) since the previous IMU frame.
     */
    double updateOrientationAndZupt(const ImuSample& imu,
                                    GaitActivity hint_activity,
                                    LocalizationOutput& out) {
        pose_.pitch_deg = imu.pitch_deg;
        pose_.map_clamped = false;

        const double raw_dyn_g = std::sqrt(
            imu.ax_g * imu.ax_g + imu.ay_g * imu.ay_g + imu.az_g * imu.az_g) - 1.0;
        if (!has_prev_acc_) {
            filtered_acc_ = raw_dyn_g;
            prev1_acc_ = raw_dyn_g;
            prev2_acc_ = raw_dyn_g;
            win_acc_max_ = raw_dyn_g;
            win_acc_min_ = raw_dyn_g;
            has_prev_acc_ = true;
        } else {
            constexpr double kAlpha = 0.30;
            filtered_acc_ = kAlpha * raw_dyn_g + (1.0 - kAlpha) * filtered_acc_;
        }
        out.filtered_accel_mag_g = filtered_acc_;

        double dyaw_rad = 0.0;
        if (!has_prev_imu_) {
            has_prev_imu_ = true;
            prev_imu_ts_ms_ = imu.timestamp_ms;
            prev_raw_yaw_deg_ = imu.yaw_deg;
            const double direct_yaw = WrapToPi(DegToRad(imu.yaw_deg) + yaw_offset_rad_);
            dyaw_rad = WrapToPi(direct_yaw - pose_.sensor_yaw_rad);
            pose_.sensor_yaw_rad = direct_yaw;
            pose_.walk_yaw_rad = direct_yaw;
            return dyaw_rad;
        }

        const uint64_t dt_ms = (imu.timestamp_ms > prev_imu_ts_ms_) ? (imu.timestamp_ms - prev_imu_ts_ms_) : 0;
        const double dt_s = (dt_ms > 0 && dt_ms <= 500) ? (static_cast<double>(dt_ms) / 1000.0) : 0.0;
        const double raw_dyaw_deg = RadToDeg(WrapToPi(DegToRad(imu.yaw_deg - prev_raw_yaw_deg_)));
        prev_imu_ts_ms_ = imu.timestamp_ms;
        prev_raw_yaw_deg_ = imu.yaw_deg;

        const double inst_rate_deg_s = (dt_s > 1e-4) ? (raw_dyaw_deg / dt_s) : 0.0;
        const bool kinematically_still =
            (std::abs(raw_dyn_g) < 0.045) &&
            (std::abs(imu.gz_deg_s) < 3.5) &&
            (std::abs(inst_rate_deg_s) < 3.5);
        const bool is_stationary =
            (hint_activity == GaitActivity::Stop && std::abs(imu.gz_deg_s) < 5.0) ||
            (hint_activity == GaitActivity::Unknown && kinematically_still);

        if (config_.enable_zupt_gyro_calibration && is_stationary && dt_s > 1e-4) {
            stationary_ms_ += dt_ms;
            if (stationary_ms_ >= 200) {
                // Exact recursive sample mean for initial samples, transitioning to smooth thermal EMA (0.05)
                const double observed_bias = (std::abs(raw_dyaw_deg) > 1e-6) ? inst_rate_deg_s : imu.gz_deg_s;
                zupt_sample_count_ += 1;
                const double alpha = std::max(0.05, 1.0 / static_cast<double>(zupt_sample_count_));
                gyro_z_bias_deg_s_ = std::clamp(
                    (1.0 - alpha) * gyro_z_bias_deg_s_ + alpha * observed_bias,
                    -4.0, 4.0);
                dyaw_rad = 0.0;
            } else {
                dyaw_rad = DegToRad(raw_dyaw_deg - gyro_z_bias_deg_s_ * dt_s);
            }
        } else {
            stationary_ms_ = 0;
            if (config_.enable_zupt_gyro_calibration && dt_s > 1e-4) {
                dyaw_rad = DegToRad(raw_dyaw_deg - gyro_z_bias_deg_s_ * dt_s);
            } else {
                dyaw_rad = DegToRad(raw_dyaw_deg);
            }
        }

        pose_.sensor_yaw_rad = WrapToPi(pose_.sensor_yaw_rad + dyaw_rad);
        pose_.walk_yaw_rad = pose_.sensor_yaw_rad;
        return dyaw_rad;
    }

    void propagateParticleYaw(double dyaw_rad) {
        if (std::abs(dyaw_rad) < 1e-9 || particles_.empty()) return;
        accum_radar_dyaw_rad_ += std::abs(dyaw_rad);
        recent_turn_abs_rad_ += std::abs(dyaw_rad);
        // Turning induces slight heading uncertainty proportional to turn angle
        const double turn_sigma = std::min(0.045, 0.030 * std::abs(dyaw_rad));
        std::normal_distribution<double> n_turn(0.0, turn_sigma);
        for (auto& p : particles_) {
            const double noise = (turn_sigma > 1e-6) ? n_turn(rng_) : 0.0;
            p.yaw_rad = WrapToPi(p.yaw_rad + dyaw_rad + noise);
        }
    }

    /**
     * @brief General map-derived local wall-tangent likelihood (zero hardcoded building angles!).
     * When walking straight near a continuous mapped wall, computes the exact local wall tangent
     * via a 1.2m baseline lateral ray pair and gently penalizes small IMU heading drift.
     */
    double corridorHeadingLikelihood(const Particle& p, const IGridMapEngine& map) const {
        const double ux = std::cos(p.yaw_rad);
        const double uy = std::sin(p.yaw_rad);
        constexpr double kHalfBase = 0.60;  // 1.2m baseline -> 5cm grid resolves ~2.4 deg cleanly
        const Point2M p_back{p.x_m - kHalfBase * ux, p.y_m - kHalfBase * uy};
        const Point2M p_fwd{p.x_m + kHalfBase * ux, p.y_m + kHalfBase * uy};
        if (!map.isTraversable(p_back.x_m, p_back.y_m) || !map.isTraversable(p_fwd.x_m, p_fwd.y_m)) {
            return 1.0;
        }

        double best_err_rad = 1e9;
        bool found_smooth_wall = false;
        for (double side_sign : {1.0, -1.0}) {
            const double lat_ang = WrapToPi(p.yaw_rad + side_sign * (kPi * 0.5));
            const double d_b = map.raycastStaticWallDist(p_back, lat_ang, 2.6);
            const double d_f = map.raycastStaticWallDist(p_fwd, lat_ang, 2.6);
            // Smooth continuous wall segment: both hit within 2.3m and slope < ~16 deg
            if (d_b < 2.30 && d_f < 2.30 && std::abs(d_b - d_f) < 0.35) {
                const double slope_err = std::abs(std::atan2(d_b - d_f, 2.0 * kHalfBase));
                if (slope_err < best_err_rad) {
                    best_err_rad = slope_err;
                    found_smooth_wall = true;
                }
            }
        }
        if (!found_smooth_wall) return 1.0;
        // Gentle mixture prior (0.25 floor) suppresses IMU yaw drift without blocking intentional diagonal paths
        constexpr double kSigmaRad = 0.055;  // ~3.1 deg
        const double p_align = std::exp(-0.5 * (best_err_rad / kSigmaRad) * (best_err_rad / kSigmaRad));
        return 0.75 * p_align + 0.25;
    }

    void applyParticleStep(double est_step_len_m,
                           double step_conf,
                           const IGridMapEngine& map,
                           LocalizationOutput& out) {
        if (particles_.empty()) {
            initParticlesAntithetic(pose_.x_m, pose_.y_m, pose_.walk_yaw_rad);
        }

        const double prev_x = pose_.x_m;
        const double prev_y = pose_.y_m;
        const double prev_yaw = pose_.walk_yaw_rad;

        // Adaptive motion noise + Liu-West parameter shrinkage (prevents artificial variance explosion)
        double mean_bias = 0.0, mean_scale = 0.0;
        for (const auto& p : particles_) {
            mean_bias += p.weight * p.yaw_bias_rad_per_step;
            mean_scale += p.weight * p.stride_scale;
        }
        double var_bias = 0.0, var_scale = 0.0;
        for (const auto& p : particles_) {
            const double db = p.yaw_bias_rad_per_step - mean_bias;
            const double ds = p.stride_scale - mean_scale;
            var_bias += p.weight * db * db;
            var_scale += p.weight * ds * ds;
        }
        constexpr double kLwA = 0.985;
        const double lw_h = std::sqrt(1.0 - kLwA * kLwA);  // ~0.173
        const double bias_jit_std = std::max(0.0020, lw_h * std::sqrt(std::max(0.0, var_bias)));
        const double scale_jit_std = std::max(0.0035, lw_h * std::sqrt(std::max(0.0, var_scale)));

        const double conf_scale = 1.25 - 0.40 * std::clamp(step_conf, 0.4, 1.0);
        std::normal_distribution<double> n_len(0.0, 0.032 * conf_scale);
        std::normal_distribution<double> n_yaw(0.0, 0.028 * conf_scale);
        std::normal_distribution<double> n_bias_rw(0.0, bias_jit_std);
        std::normal_distribution<double> n_scale_rw(0.0, scale_jit_std);

        const bool walking_straight = (recent_turn_abs_rad_ < DegToRad(10.0));
        recent_turn_abs_rad_ = 0.0;

        int alive_count = 0;
        double weight_sum = 0.0;
        const size_t n = particles_.size();

        for (size_t i = 0; i < n; i += 2) {
            const double dl = n_len(rng_);
            const double dy = n_yaw(rng_);
            const double db = n_bias_rw(rng_);
            const double ds = n_scale_rw(rng_);

            auto step_one = [&](Particle& p, double sgn) {
                p.yaw_bias_rad_per_step = std::clamp(
                    kLwA * p.yaw_bias_rad_per_step + (1.0 - kLwA) * mean_bias + sgn * db,
                    -0.055, 0.055);
                p.stride_scale = std::clamp(
                    kLwA * p.stride_scale + (1.0 - kLwA) * mean_scale + sgn * ds,
                    0.78, 1.25);
                p.yaw_rad = WrapToPi(p.yaw_rad + p.yaw_bias_rad_per_step + sgn * dy);
                const double L = std::clamp(est_step_len_m * p.stride_scale + sgn * dl, 0.15, 1.05);

                const Point2M from{p.x_m, p.y_m};
                const Point2M to{
                    p.x_m + L * std::cos(p.yaw_rad),
                    p.y_m + L * std::sin(p.yaw_rad)
                };

                if (map.isTraversable(to.x_m, to.y_m) &&
                    map.isSegmentCollisionFree(from, to, /*check_temporal_obs=*/false)) {
                    p.x_m = to.x_m;
                    p.y_m = to.y_m;
                    p.alive = true;
                    const GridIndex g = map.worldToGrid(to.x_m, to.y_m);
                    const double pen = map.traversalPenaltyCost(g.col, g.row);
                    // Smooth corridor clearance prior without blocking narrow doorways
                    p.weight *= std::exp(-0.22 * std::min(pen, 4.5));
                    if (config_.enable_corridor_heading_aid && walking_straight) {
                        p.weight *= corridorHeadingLikelihood(p, map);
                    }
                    alive_count += 1;
                } else {
                    p.alive = false;
                    p.weight *= 1e-6;
                }
                weight_sum += p.weight;
            };

            step_one(particles_[i], 1.0);
            if (i + 1 < n) {
                step_one(particles_[i + 1], -1.0);
            }
        }

        if (alive_count == 0 || weight_sum <= 1e-12) {
            // Graceful recovery if all hypotheses hit a wall: backoff + safe snap + re-disperse
            pose_.x_m = prev_x;
            pose_.y_m = prev_y;
            pose_.walk_yaw_rad = prev_yaw;
            advanceSinglePointWithMapMatching(est_step_len_m, map);
            reDisperseAroundSafePose(pose_.x_m, pose_.y_m, pose_.walk_yaw_rad, map);
            pose_.map_clamped = true;
            out.pose = pose_;
            return;
        }

        normalizeWeights();
        maybeSystematicResample(map, /*force_replace_dead=*/(alive_count < static_cast<int>(n * 0.85)));
    }

    void processRadarAndMaybeUpdateParticles(const ImuSample& imu,
                                             const RadarSample& radar,
                                             const IGridMapEngine& map,
                                             bool just_stepped,
                                             LocalizationOutput& out) {
        // 1. Validate radar mount pitch & horizontal distance first
        RadarValidity validity = RadarValidity::InvalidTimeoutOrNoData;
        double horiz_m = 9.99;
        validateRadarRaw(imu, radar, validity, horiz_m);
        out.radar_validity = validity;
        out.radar_horiz_dist_m = horiz_m;

        // 2. Motion-gated radar wall-distance likelihood update:
        //    NEVER repeatedly re-weight & resample on correlated static frames while standing still!
        const bool motion_or_turn = !has_radar_update_ || just_stepped || (accum_radar_dyaw_rad_ >= DegToRad(8.0));

        if (config_.enable_radar_localization_aid &&
            !particles_.empty() &&
            motion_or_turn &&
            (validity == RadarValidity::ValidObstacle || validity == RadarValidity::ValidClear)) {
            bool updated = false;
            if (validity == RadarValidity::ValidObstacle && horiz_m >= 0.20 && horiz_m <= 5.50) {
                constexpr double kSigmaM = 0.13;
                constexpr double kInv2Sig2 = 0.5 / (kSigmaM * kSigmaM);
                for (auto& p : particles_) {
                    if (!p.alive) continue;
                    const double d_wall = map.raycastStaticWallDist(Point2M{p.x_m, p.y_m}, p.yaw_rad, 6.0);
                    const double err = horiz_m - d_wall;
                    const double p_hit = std::exp(-err * err * kInv2Sig2);
                    double lik = 1.0;
                    if (horiz_m < d_wall - 0.40) {
                        // Shorter than expected static wall -> likely dynamic pedestrian:
                        // high robust floor keeps particle cloud immune to dynamic obstacles!
                        lik = 0.50 * p_hit + 0.50;
                    } else if (horiz_m > d_wall + 0.40) {
                        // Radar sees well past supposed wall -> strong evidence particle missed corridor/door!
                        lik = 0.95 * p_hit + 0.05;
                    } else {
                        // Clean agreement with mapped static wall -> sharpens along-track, heading & stride scale!
                        lik = 0.94 * p_hit + 0.06;
                    }
                    p.weight *= lik;
                }
                updated = true;
            } else if (validity == RadarValidity::ValidClear) {
                // Radar reports open space -> penalize particles staring straight into a close wall
                for (auto& p : particles_) {
                    if (!p.alive) continue;
                    const double d_wall = map.raycastStaticWallDist(Point2M{p.x_m, p.y_m}, p.yaw_rad, 3.0);
                    if (d_wall < 1.35) {
                        p.weight *= 0.20;
                    }
                }
                updated = true;
            }

            if (updated) {
                normalizeWeights();
                maybeSystematicResample(map, /*force_replace_dead=*/false);
                extractPosteriorPose(map);
                last_radar_update_ms_ = radar.timestamp_ms;
                has_radar_update_ = true;
                accum_radar_dyaw_rad_ = 0.0;
            }
        }

        // 3. Dynamic obstacle projection using updated posterior pose
        if (validity == RadarValidity::ValidObstacle) {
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
    }

    void normalizeWeights() {
        double sum = 0.0;
        for (const auto& p : particles_) sum += p.weight;
        if (sum <= 1e-12) {
            const double inv_n = 1.0 / static_cast<double>(particles_.size());
            for (auto& p : particles_) p.weight = inv_n;
            return;
        }
        const double inv = 1.0 / sum;
        for (auto& p : particles_) p.weight *= inv;
    }

    void maybeSystematicResample(const IGridMapEngine& map, bool force_replace_dead) {
        const size_t n = particles_.size();
        double sum_sq = 0.0;
        for (const auto& p : particles_) sum_sq += p.weight * p.weight;
        const double n_eff = (sum_sq > 1e-12) ? (1.0 / sum_sq) : 0.0;

        if (!force_replace_dead && n_eff >= 0.55 * static_cast<double>(n)) {
            return;
        }

        std::vector<Particle> next;
        next.reserve(n);
        std::uniform_real_distribution<double> uni(0.0, 1.0 / static_cast<double>(n));
        std::normal_distribution<double> rough_xy(0.0, 0.010);
        std::normal_distribution<double> rough_yaw(0.0, 0.004);

        const double step = 1.0 / static_cast<double>(n);
        double u = uni(rng_);
        double cdf = particles_[0].weight;
        size_t idx = 0;

        for (size_t i = 0; i < n; ++i) {
            const double target = u + static_cast<double>(i) * step;
            while (target > cdf && idx + 1 < n) {
                ++idx;
                cdf += particles_[idx].weight;
            }
            Particle c = particles_[idx];
            c.weight = step;
            c.alive = true;
            // Mild Liu-West roughening jitter only if target cell remains safely traversable
            const double jx = c.x_m + rough_xy(rng_);
            const double jy = c.y_m + rough_xy(rng_);
            if (map.isTraversable(jx, jy)) {
                c.x_m = jx;
                c.y_m = jy;
            }
            c.yaw_rad = WrapToPi(c.yaw_rad + rough_yaw(rng_));
            next.push_back(c);
        }
        particles_.swap(next);
    }

    void reDisperseAroundSafePose(double sx, double sy, double syaw, const IGridMapEngine& map) {
        const size_t n = particles_.size();
        const double w0 = 1.0 / static_cast<double>(n);
        std::normal_distribution<double> n_xy(0.0, 0.22);
        std::normal_distribution<double> n_yaw(0.0, DegToRad(8.0));
        std::normal_distribution<double> n_scale(1.0, 0.08);
        std::normal_distribution<double> n_bias(0.0, 0.015);

        for (auto& p : particles_) {
            double px = sx;
            double py = sy;
            for (int tries = 0; tries < 6; ++tries) {
                const double tx = sx + n_xy(rng_);
                const double ty = sy + n_xy(rng_);
                if (map.isTraversable(tx, ty)) {
                    px = tx;
                    py = ty;
                    break;
                }
            }
            p.x_m = px;
            p.y_m = py;
            p.yaw_rad = WrapToPi(syaw + n_yaw(rng_));
            p.yaw_bias_rad_per_step = std::clamp(n_bias(rng_), -0.05, 0.05);
            p.stride_scale = std::clamp(n_scale(rng_), 0.80, 1.22);
            p.weight = w0;
            p.alive = true;
        }
    }

    void extractPosteriorPose(const IGridMapEngine& map) {
        if (particles_.empty()) return;

        double mx = 0.0, my = 0.0;
        double sum_cos = 0.0, sum_sin = 0.0;
        double m_scale = 0.0;
        double alive_w = 0.0;
        size_t best_i = 0;
        double best_w = -1.0;

        for (size_t i = 0; i < particles_.size(); ++i) {
            const auto& p = particles_[i];
            mx += p.weight * p.x_m;
            my += p.weight * p.y_m;
            sum_cos += p.weight * std::cos(p.yaw_rad);
            sum_sin += p.weight * std::sin(p.yaw_rad);
            m_scale += p.weight * p.stride_scale;
            if (p.alive) alive_w += p.weight;
            if (p.alive && p.weight > best_w) {
                best_w = p.weight;
                best_i = i;
            }
        }

        const double myaw = std::atan2(sum_sin, sum_cos);
        double var_xy = 0.0;
        double var_yaw = 0.0;
        for (const auto& p : particles_) {
            const double dx = p.x_m - mx;
            const double dy = p.y_m - my;
            const double dyaw = WrapToPi(p.yaw_rad - myaw);
            var_xy += p.weight * (dx * dx + dy * dy);
            var_yaw += p.weight * (dyaw * dyaw);
        }

        // Wall-safe posterior guard: if bimodal mean lands inside an obstacle, use local cluster around MAP particle
        if (!map.isTraversable(mx, my)) {
            const auto& anchor = particles_[best_i];
            double cx = 0.0, cy = 0.0, cw = 0.0;
            for (const auto& p : particles_) {
                if (!p.alive) continue;
                if (std::hypot(p.x_m - anchor.x_m, p.y_m - anchor.y_m) <= 0.60) {
                    cx += p.weight * p.x_m;
                    cy += p.weight * p.y_m;
                    cw += p.weight;
                }
            }
            if (cw > 1e-9 && map.isTraversable(cx / cw, cy / cw)) {
                mx = cx / cw;
                my = cy / cw;
            } else {
                mx = anchor.x_m;
                my = anchor.y_m;
            }
        }

        pose_.x_m = mx;
        pose_.y_m = my;
        pose_.walk_yaw_rad = myaw;
        pose_.sensor_yaw_rad = myaw;
        pose_.pos_std_m = std::sqrt(std::max(0.0, var_xy));
        pose_.yaw_std_deg = RadToDeg(std::sqrt(std::max(0.0, var_yaw)));
        pose_.estimated_stride_scale = m_scale;
        pose_.localization_confidence = std::clamp(std::exp(-0.8 * pose_.pos_std_m) * alive_w, 0.0, 1.0);
    }

    void advanceSinglePointWithMapMatching(double step_len_m, const IGridMapEngine& map) {
        const Point2M prev_pt{pose_.x_m, pose_.y_m};
        const Point2M cand_pt{
            pose_.x_m + step_len_m * std::cos(pose_.walk_yaw_rad),
            pose_.y_m + step_len_m * std::sin(pose_.walk_yaw_rad)
        };

        if (map.isTraversable(cand_pt.x_m, cand_pt.y_m) &&
            map.isSegmentCollisionFree(prev_pt, cand_pt, /*check_temporal_obs=*/false)) {
            pose_.x_m = cand_pt.x_m;
            pose_.y_m = cand_pt.y_m;
            return;
        }

        Point2M best_pt = prev_pt;
        for (double frac : {0.6, 0.3}) {
            const Point2M try_pt{
                prev_pt.x_m + frac * (cand_pt.x_m - prev_pt.x_m),
                prev_pt.y_m + frac * (cand_pt.y_m - prev_pt.y_m)
            };
            if (map.isTraversable(try_pt.x_m, try_pt.y_m) &&
                map.isSegmentCollisionFree(prev_pt, try_pt, false)) {
                best_pt = try_pt;
                break;
            }
        }
        const Point2M snapped = map.snapToNearestSafePoint(best_pt);
        if (map.isTraversable(snapped.x_m, snapped.y_m) &&
            map.isSegmentCollisionFree(prev_pt, snapped, false)) {
            pose_.x_m = snapped.x_m;
            pose_.y_m = snapped.y_m;
        }
        pose_.map_clamped = true;
    }

    bool detectLegacyPeakStep(const ImuSample& imu, double& step_len_m) {
        win_acc_max_ = std::max(win_acc_max_, filtered_acc_);
        win_acc_min_ = std::min(win_acc_min_, filtered_acc_);

        constexpr double kPeakThresholdG = 0.16;
        constexpr double kMinPeakToValleyG = 0.22;
        constexpr uint64_t kMinStepIntervalMs = 280;

        const bool is_local_peak = (prev1_acc_ > prev2_acc_) && (prev1_acc_ >= filtered_acc_);
        const bool refractory_ok = !has_last_step_ ||
            (imu.timestamp_ms >= last_step_ts_ms_ && (imu.timestamp_ms - last_step_ts_ms_) >= kMinStepIntervalMs);

        bool triggered = false;
        if (is_local_peak &&
            prev1_acc_ >= kPeakThresholdG &&
            (win_acc_max_ - win_acc_min_) >= kMinPeakToValleyG &&
            refractory_ok) {
            const double span = std::max(0.05, win_acc_max_ - win_acc_min_);
            step_len_m = std::clamp(config_.weinberg_k * std::pow(span, 0.25), 0.30, 0.90);
            win_acc_max_ = filtered_acc_;
            win_acc_min_ = filtered_acc_;
            triggered = true;
        }

        prev2_acc_ = prev1_acc_;
        prev1_acc_ = filtered_acc_;
        return triggered;
    }

    void validateRadarRaw(const ImuSample& imu,
                          const RadarSample& radar,
                          RadarValidity& out_validity,
                          double& out_horiz_m) const {
        RadarMountMode mode = config_.radar_mount_mode;
        if (imu.source == ImuSource::WaistExternalImu &&
            mode == RadarMountMode::CanePitchCompensated) {
            mode = RadarMountMode::WaistHorizontal;
        }

        double tilt_diff_deg = 0.0;
        bool apply_pitch_projection = false;
        if (mode == RadarMountMode::CanePitchCompensated && imu.source == ImuSource::CaneExternalImu) {
            tilt_diff_deg = imu.pitch_deg + config_.radar_mount_pitch_offset_deg;
            apply_pitch_projection = true;
        } else if (mode == RadarMountMode::WaistHorizontal) {
            tilt_diff_deg = imu.pitch_deg + config_.waist_radar_pitch_offset_deg;
            apply_pitch_projection = true;
        }

        if (apply_pitch_projection && std::abs(tilt_diff_deg) > config_.radar_pitch_tolerance_deg) {
            out_validity = RadarValidity::InvalidPitchOutOfRange;
            out_horiz_m = 9.99;
            return;
        }

        if (radar.state == 0 && radar.dist_cm >= 900) {
            out_validity = RadarValidity::ValidClear;
            out_horiz_m = 9.99;
            return;
        }

        if (radar.state > 0 && radar.dist_cm < 900) {
            double horiz_m = radar.dist_cm / 100.0;
            if (apply_pitch_projection) {
                horiz_m *= std::cos(DegToRad(tilt_diff_deg));
            }
            out_validity = RadarValidity::ValidObstacle;
            out_horiz_m = horiz_m;
            return;
        }

        out_validity = RadarValidity::InvalidTimeoutOrNoData;
        out_horiz_m = 9.99;
    }

    void evaluateRadarMeasurement(const ImuSample& imu,
                                  const RadarSample& radar,
                                  const IGridMapEngine& map,
                                  LocalizationOutput& out) const {
        RadarValidity validity = RadarValidity::InvalidTimeoutOrNoData;
        double horiz_m = 9.99;
        validateRadarRaw(imu, radar, validity, horiz_m);
        out.radar_validity = validity;
        out.radar_horiz_dist_m = horiz_m;

        if (validity == RadarValidity::ValidObstacle) {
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
    }

    AlgorithmConfig config_;
    PoseEstimate pose_;
    double yaw_offset_rad_{0.0};
    double prev_raw_yaw_deg_{0.0};
    bool has_prev_imu_{false};
    uint64_t prev_imu_ts_ms_{0};

    double gyro_z_bias_deg_s_{0.0};
    uint64_t stationary_ms_{0};
    uint64_t zupt_sample_count_{0};

    bool has_prev_acc_{false};
    double filtered_acc_{0.0};
    double prev1_acc_{0.0};
    double prev2_acc_{0.0};
    double win_acc_max_{0.0};
    double win_acc_min_{0.0};
    uint64_t last_step_ts_ms_{0};
    bool has_last_step_{false};
    uint64_t last_radar_update_ms_{0};
    bool has_radar_update_{false};
    double accum_radar_dyaw_rad_{0.0};
    double recent_turn_abs_rad_{0.0};

    std::mt19937 rng_;
    std::vector<Particle> particles_;
};

std::unique_ptr<ILocalizationEngine> CreateLocalizationEngine(const AlgorithmConfig& cfg) {
    return std::make_unique<PdrMapMatcher>(cfg);
}

}  // namespace pathguard
