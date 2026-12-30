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

        if (std::isfinite(current_raw_yaw_deg)) {
            yaw_offset_rad_ = WrapToPi(init_map_yaw_rad - DegToRad(current_raw_yaw_deg));
            prev_raw_yaw_deg_ = current_raw_yaw_deg;
            calibrated_raw_yaw_deg_ = current_raw_yaw_deg;
            align_yaw_on_next_imu_ = false;
        } else {
            yaw_offset_rad_ = 0.0;
            prev_raw_yaw_deg_ = 0.0;
            calibrated_raw_yaw_deg_ = 0.0;
            align_yaw_on_next_imu_ = true;
        }
        has_prev_imu_ = false;
        prev_imu_ts_ms_ = 0;
        prev_imu_source_ = ImuSource::CaneExternalImu;

        gyro_z_bias_deg_s_ = 0.0;
        stationary_ms_ = 0;
        zupt_sample_count_ = 0;
        gravity_mag_g_ = 1.0;
        has_prev_acc_ = false;
        filtered_acc_stage1_ = 0.0;
        filtered_acc_ = 0.0;
        prev1_acc_ = 0.0;
        prev2_acc_ = 0.0;
        win_acc_max_ = 0.0;
        win_acc_min_ = 0.0;
        gz_ema_deg_s_ = 0.0;
        last_step_ts_ms_ = 0;
        has_last_step_ = false;
        last_android_step_ts_ms_ = 0;
        has_last_android_step_ = false;
        last_radar_update_ms_ = 0;
        has_radar_update_ = false;
        accum_radar_dyaw_rad_ = 0.0;
        recent_turn_abs_rad_ = 0.0;

        // Reset Dual-IMU fusion state (external JY61P + Android 9-axis ImuCollector)
        has_android_imu_ = false;
        android_ingested_since_update_ = false;
        android_yaw_offset_rad_ = 0.0;
        prev_android_ccw_rad_ = 0.0;
        prev_android_ts_ms_ = 0;
        latest_android_map_yaw_rad_ = WrapToPi(init_map_yaw_rad);
        smooth_android_map_yaw_rad_ = WrapToPi(init_map_yaw_rad);
        smooth_jy_map_yaw_rad_ = WrapToPi(init_map_yaw_rad);
        latest_android_dyaw_rad_ = 0.0;
        latest_android_smooth_dyaw_rad_ = 0.0;
        latest_android_dt_ms_ = 0;
        android_has_prev_acc_ = false;
        android_filtered_acc_ = 0.0;
        android_prev1_acc_ = 0.0;
        android_prev2_acc_ = 0.0;
        android_win_acc_max_ = 0.0;
        android_win_acc_min_ = 0.0;
        android_recent_dyn_g_ = 0.0;
        recent_primary_step_len_m_ = 0.60;
        has_primary_step_len_ = false;
        jy61p_stale_ms_ = 0;
        android_stale_ms_ = 0;
        jy61p_was_offline_ = false;
        android_was_offline_ = false;
        mag_cooldown_ms_ = 0;
        android_clean_ms_ = 0;
        android_anchor_active_ = false;
        ema_rate_diff_deg_s_ = 0.0;
        dual_diag_ = DualImuDiagnostics{};
        dual_diag_.mode = DualImuFusionMode::Jy61pOnly;
        dual_diag_.android_map_yaw_deg = RadToDeg(WrapToPi(init_map_yaw_rad));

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
            const bool radar_updated = processRadarAndMaybeUpdateParticles(imu, radar, map, stepped, out);
            if (stepped || radar_updated) {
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
        dual_diag_.mode = DualImuFusionMode::Jy61pOnly;
        dual_diag_.jy61p_online = true;
        out.dual_imu = dual_diag_;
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
            const bool radar_updated = processRadarAndMaybeUpdateParticles(imu, radar, map, stepped_forward, out);
            if (stepped_forward || radar_updated) {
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
        dual_diag_.mode = DualImuFusionMode::Jy61pOnly;
        dual_diag_.jy61p_online = true;
        out.dual_imu = dual_diag_;
        out.pose = pose_;
        return out;
    }

    void feedAndroidImu(const ImuSample& android_imu) override {
        ingestAndroidImuSample(android_imu);
    }

    LocalizationOutput updateWithDualImu(const std::optional<ImuSample>& jy61p_imu,
                                         const std::optional<ImuSample>& android_imu,
                                         const RadarSample& radar,
                                         const std::optional<GaitModelOutput>& gait,
                                         const IGridMapEngine& map) override {
        LocalizationOutput out{};
        if (gait.has_value()) {
            out.current_activity = gait->activity;
        }

        if (android_imu.has_value()) {
            ingestAndroidImuSample(*android_imu);
        }

        // Determine per-channel clock-independent dt and online/freshness status
        uint64_t jy_dt_ms = 20;
        if (jy61p_imu.has_value() && has_prev_imu_ && jy61p_imu->timestamp_ms > prev_imu_ts_ms_) {
            const uint64_t d = jy61p_imu->timestamp_ms - prev_imu_ts_ms_;
            if (d <= 500) jy_dt_ms = d;
        }
        const uint64_t and_dt_ms = (latest_android_dt_ms_ > 0 && latest_android_dt_ms_ <= 500)
            ? latest_android_dt_ms_
            : 20;
        const uint64_t step_dt_ms = jy61p_imu.has_value() ? jy_dt_ms : and_dt_ms;

        bool jy_online = false;
        if (jy61p_imu.has_value()) {
            jy_online = true;
            jy61p_stale_ms_ = 0;
        } else {
            jy61p_stale_ms_ += step_dt_ms;
            jy_online = false;
        }

        bool and_online = false;
        if (android_ingested_since_update_) {
            and_online = true;
            android_stale_ms_ = 0;
            android_ingested_since_update_ = false;
        } else if (has_android_imu_) {
            android_stale_ms_ += step_dt_ms;
            and_online = (android_stale_ms_ <= config_.imu_dropout_timeout_ms);
        }

        dual_diag_.jy61p_online = jy_online;
        dual_diag_.android_imu_online = and_online;
        dual_diag_.magnetic_disturbance_detected = false;
        dual_diag_.android_heading_weight = 0.0;
        dual_diag_.heading_innovation_deg = 0.0;
        dual_diag_.android_map_yaw_deg = RadToDeg(latest_android_map_yaw_rad_);
        android_anchor_active_ = false;

        // Case 0: Both IMU sources unavailable -> pause navigation safely
        if (!jy_online && !and_online) {
            dual_diag_.mode = DualImuFusionMode::BothUnavailable;
            jy61p_was_offline_ = true;
            android_was_offline_ = true;
            out.nav_paused = true;
            out.dual_imu = dual_diag_;
            out.pose = pose_;
            return out;
        }

        const GaitActivity hint_activity = gait.has_value() ? gait->activity : GaitActivity::Unknown;

        // Bumpless re-synchronization when a previously disconnected IMU reconnects
        if (jy_online && jy61p_was_offline_) {
            prev_raw_yaw_deg_ = jy61p_imu->yaw_deg;
            prev_imu_ts_ms_ = jy61p_imu->timestamp_ms;
            has_prev_imu_ = true;
            yaw_offset_rad_ = WrapToPi(pose_.walk_yaw_rad - DegToRad(jy61p_imu->yaw_deg));
            has_prev_acc_ = false;
            stationary_ms_ = 0;
            smooth_jy_map_yaw_rad_ = pose_.walk_yaw_rad;
            jy61p_was_offline_ = false;
        }
        if (and_online && android_was_offline_ && pose_.localization_confidence >= 0.45) {
            const double cur_and_ccw = androidRawToCcwRad(latest_android_sample_.yaw_deg);
            android_yaw_offset_rad_ = WrapToPi(pose_.walk_yaw_rad - cur_and_ccw);
            prev_android_ccw_rad_ = cur_and_ccw;
            latest_android_map_yaw_rad_ = pose_.walk_yaw_rad;
            smooth_android_map_yaw_rad_ = pose_.walk_yaw_rad;
            latest_android_dyaw_rad_ = 0.0;
            latest_android_smooth_dyaw_rad_ = 0.0;
            android_has_prev_acc_ = false;
            android_was_offline_ = false;
        }
        if (!jy_online) jy61p_was_offline_ = true;
        if (!and_online) android_was_offline_ = true;

        double dyaw_rad = 0.0;
        ImuSample active_imu_for_radar{};
        bool stepped_forward = false;
        bool pivot_step = false;
        double step_len_m = 0.0;
        double step_conf = 0.78;
        uint64_t step_ts = 0;

        if (jy_online) {
            active_imu_for_radar = *jy61p_imu;
            step_ts = jy61p_imu->timestamp_ms;
            const double jy_dyaw_rad = updateOrientationAndZupt(*jy61p_imu, hint_activity, out);
            dyaw_rad = jy_dyaw_rad;

            if (and_online && config_.enable_dual_imu_fusion) {
                dual_diag_.mode = DualImuFusionMode::DualImuFused;
                const double dt_s = std::max(0.005, static_cast<double>(step_dt_ms) / 1000.0);
                const double and_smooth_dyaw = latest_android_smooth_dyaw_rad_;
                latest_android_dyaw_rad_ = 0.0;
                latest_android_smooth_dyaw_rad_ = 0.0;

                // Apply identical LPF to JY61P yaw so real fast turns cancel out with ZERO phase lag!
                constexpr double kSmoothAlpha = 0.25;
                const double prev_smooth_jy = smooth_jy_map_yaw_rad_;
                smooth_jy_map_yaw_rad_ = WrapToPi(
                    prev_smooth_jy + kSmoothAlpha * WrapToPi(pose_.walk_yaw_rad - prev_smooth_jy));
                const double jy_smooth_dyaw = WrapToPi(smooth_jy_map_yaw_rad_ - prev_smooth_jy);

                // Innovation & matched-filter rate-consistency gate against magnetic anomalies
                const double signed_rate_diff_deg_s = RadToDeg(WrapToPi(and_smooth_dyaw - jy_smooth_dyaw)) / dt_s;
                ema_rate_diff_deg_s_ = 0.85 * ema_rate_diff_deg_s_ + 0.15 * signed_rate_diff_deg_s;
                const double raw_innov_rad = WrapToPi(latest_android_map_yaw_rad_ - pose_.walk_yaw_rad);
                const double smooth_innov_rad = WrapToPi(smooth_android_map_yaw_rad_ - smooth_jy_map_yaw_rad_);
                const double heading_innov_deg = std::max(
                    std::abs(RadToDeg(raw_innov_rad)), std::abs(RadToDeg(smooth_innov_rad)));
                dual_diag_.heading_innovation_deg = std::abs(RadToDeg(smooth_innov_rad));

                const bool mag_anomaly =
                    (std::abs(ema_rate_diff_deg_s_) > config_.dual_imu_max_yaw_rate_diff_deg_s) ||
                    (heading_innov_deg > config_.dual_imu_max_heading_innovation_deg);

                if (mag_anomaly) {
                    mag_cooldown_ms_ = config_.dual_imu_mag_cooldown_ms;
                    android_clean_ms_ = 0;
                    dual_diag_.magnetic_disturbance_detected = true;
                    dual_diag_.android_heading_weight = 0.0;
                } else if (mag_cooldown_ms_ > 0) {
                    mag_cooldown_ms_ = (mag_cooldown_ms_ > step_dt_ms) ? (mag_cooldown_ms_ - step_dt_ms) : 0;
                    dual_diag_.magnetic_disturbance_detected = true;
                    dual_diag_.android_heading_weight = 0.0;
                } else {
                    android_clean_ms_ = std::min<uint64_t>(10000, android_clean_ms_ + step_dt_ms);
                    const double ramp = std::min(1.0, static_cast<double>(android_clean_ms_) / 200.0);
                    const double taper = std::exp(-0.5 * (dual_diag_.heading_innovation_deg / 12.0) *
                                                  (dual_diag_.heading_innovation_deg / 12.0));
                    const double eff_w = std::clamp(config_.dual_imu_android_inc_weight, 0.0, 0.5) * ramp * taper;

                    // Frequency-domain complementary fusion:
                    //   High-freq: JY61P low-noise gyro increments (immune to Android 50Hz quantization jitter)
                    //   Low-freq : Android 9-axis drift-free heading anchor cancels residual gyro drift
                    const double anchor_gain = 0.16 * eff_w;  // ~0.04/frame @ eff_w=0.25 (tau ~0.5s)
                    const double anchor_pull = std::clamp(
                        anchor_gain * smooth_innov_rad, -DegToRad(2.0), DegToRad(2.0));

                    dyaw_rad = WrapToPi(jy_dyaw_rad + anchor_pull);
                    pose_.sensor_yaw_rad = WrapToPi(pose_.sensor_yaw_rad + anchor_pull);
                    pose_.walk_yaw_rad = pose_.sensor_yaw_rad;

                    dual_diag_.android_heading_weight = eff_w;
                    android_anchor_active_ = (android_clean_ms_ >= 200);
                }
            } else {
                dual_diag_.mode = DualImuFusionMode::Jy61pOnly;
            }
        } else {
            // AndroidImuFallback: seamless bumpless takeover from Android ImuCollector (phone_imu)
            dual_diag_.mode = DualImuFusionMode::AndroidImuFallback;
            active_imu_for_radar = latest_android_sample_;
            active_imu_for_radar.source = ImuSource::AndroidPhoneImu;
            step_ts = latest_android_sample_.timestamp_ms;

            dyaw_rad = latest_android_dyaw_rad_;
            latest_android_dyaw_rad_ = 0.0;
            latest_android_smooth_dyaw_rad_ = 0.0;
            pose_.sensor_yaw_rad = WrapToPi(pose_.sensor_yaw_rad + dyaw_rad);
            pose_.walk_yaw_rad = pose_.sensor_yaw_rad;
            pose_.pitch_deg = latest_android_sample_.pitch_deg;
            pose_.map_clamped = false;
            out.filtered_accel_mag_g = android_filtered_acc_;
            dual_diag_.android_heading_weight = 1.0;
            android_anchor_active_ = true;
        }

        // Gait / step source handling (strict single-source counting, zero double-count)
        if (gait.has_value() && !gait->stream_valid && jy_online) {
            out.nav_paused = true;
            if (config_.enable_particle_filter) {
                propagateParticleYaw(dyaw_rad);
            }
            evaluateRadarMeasurement(active_imu_for_radar, radar, map, out);
            pose_.estimated_gyro_z_bias_deg_s = gyro_z_bias_deg_s_;
            out.dual_imu = dual_diag_;
            out.pose = pose_;
            return out;
        }

        if (jy_online && gait.has_value() && config_.step_source == StepInputSource::DeepLearningGait) {
            step_conf = std::clamp(gait->confidence, 0.4, 1.0);
            if (gait->timestamp_ms > 0) step_ts = gait->timestamp_ms;
            if (gait->step_event &&
                gait->activity != GaitActivity::Stop &&
                gait->activity != GaitActivity::Shake) {
                if (gait->activity == GaitActivity::Turn) {
                    pivot_step = true;
                } else {
                    step_len_m = gait->estimated_step_length_m > 1e-6
                        ? gait->estimated_step_length_m
                        : DefaultStepLengthForActivity(gait->activity);
                    if (step_len_m > 1e-6) {
                        step_len_m = std::clamp(step_len_m, 0.20, 0.95);
                        stepped_forward = true;
                    } else {
                        pivot_step = true;
                    }
                }
            }
        } else if (jy_online) {
            stepped_forward = detectLegacyPeakStep(*jy61p_imu, step_len_m);
            // Cross-verify step energy with Android accelerometer when dual-IMU active
            if (dual_diag_.mode == DualImuFusionMode::DualImuFused) {
                step_conf = (android_recent_dyn_g_ >= 0.08) ? 0.88 : 0.65;
            } else {
                step_conf = 0.75;
            }
        } else {
            // AndroidImuFallback step detection using dedicated Android accelerometer state
            stepped_forward = detectAndroidFallbackPeakStep(latest_android_sample_, step_len_m);
            step_conf = 0.72;
        }

        if (config_.enable_particle_filter) {
            propagateParticleYaw(dyaw_rad);
            if (stepped_forward) {
                applyParticleStep(step_len_m, step_conf, map, out);
                pose_.step_count += 1;
                out.step_detected = true;
                if (jy_online) {
                    last_step_ts_ms_ = step_ts;
                    has_last_step_ = true;
                    if (step_len_m > 0.15) {
                        recent_primary_step_len_m_ = has_primary_step_len_
                            ? (0.75 * recent_primary_step_len_m_ + 0.25 * step_len_m)
                            : step_len_m;
                        has_primary_step_len_ = true;
                    }
                } else {
                    last_android_step_ts_ms_ = step_ts;
                    has_last_android_step_ = true;
                }
            } else if (pivot_step) {
                pose_.step_count += 1;
                out.step_detected = true;
                if (jy_online) {
                    last_step_ts_ms_ = step_ts;
                    has_last_step_ = true;
                    if (step_len_m > 0.15) {
                        recent_primary_step_len_m_ = has_primary_step_len_
                            ? (0.75 * recent_primary_step_len_m_ + 0.25 * step_len_m)
                            : step_len_m;
                        has_primary_step_len_ = true;
                    }
                } else {
                    last_android_step_ts_ms_ = step_ts;
                    has_last_android_step_ = true;
                }
            }
            const bool radar_updated = processRadarAndMaybeUpdateParticles(
                active_imu_for_radar, radar, map, stepped_forward, out);
            if (stepped_forward || radar_updated) {
                extractPosteriorPose(map);
            }
        } else {
            if (stepped_forward) {
                advanceSinglePointWithMapMatching(step_len_m, map);
                pose_.step_count += 1;
                out.step_detected = true;
                if (jy_online) {
                    last_step_ts_ms_ = step_ts;
                    has_last_step_ = true;
                    if (step_len_m > 0.15) {
                        recent_primary_step_len_m_ = has_primary_step_len_
                            ? (0.75 * recent_primary_step_len_m_ + 0.25 * step_len_m)
                            : step_len_m;
                        has_primary_step_len_ = true;
                    }
                } else {
                    last_android_step_ts_ms_ = step_ts;
                    has_last_android_step_ = true;
                }
            } else if (pivot_step) {
                pose_.step_count += 1;
                out.step_detected = true;
                if (jy_online) {
                    last_step_ts_ms_ = step_ts;
                    has_last_step_ = true;
                    if (step_len_m > 0.15) {
                        recent_primary_step_len_m_ = has_primary_step_len_
                            ? (0.75 * recent_primary_step_len_m_ + 0.25 * step_len_m)
                            : step_len_m;
                        has_primary_step_len_ = true;
                    }
                } else {
                    last_android_step_ts_ms_ = step_ts;
                    has_last_android_step_ = true;
                }
            }
            evaluateRadarMeasurement(active_imu_for_radar, radar, map, out);
        }

        pose_.estimated_gyro_z_bias_deg_s = gyro_z_bias_deg_s_;
        out.dual_imu = dual_diag_;
        out.pose = pose_;
        return out;
    }

    DualImuDiagnostics dualImuDiagnostics() const override { return dual_diag_; }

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

    double normalizeRawYawDeg(const ImuSample& imu) const {
        return (imu.source == ImuSource::AndroidPhoneImu && config_.android_yaw_clockwise)
                   ? -imu.yaw_deg
                   : imu.yaw_deg;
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

        const double acc_mag_g = std::sqrt(
            imu.ax_g * imu.ax_g + imu.ay_g * imu.ay_g + imu.az_g * imu.az_g);
        // Ignore empty / placeholder all-zero IMU frames (e.g. radar-only packet with has_imu=0)
        if (acc_mag_g < 0.20) {
            out.filtered_accel_mag_g = 0.0;
            return 0.0;
        }

        // Symmetric DC-blocking gravity baseline (tau ~1.3s @ 50Hz): converges to true static |g|
        // (e.g. 0.95g ~ 1.05g) even if calibrated mid-stride, without ever locking onto a step peak.
        if (acc_mag_g >= 0.50 && acc_mag_g <= 2.00) {
            constexpr double kGravDcAlpha = 0.015;
            gravity_mag_g_ = std::clamp(
                (1.0 - kGravDcAlpha) * gravity_mag_g_ + kGravDcAlpha * acc_mag_g,
                0.85, 1.15);
        }
        const double raw_dyn_g = acc_mag_g - gravity_mag_g_;
        if (!has_prev_acc_) {
            filtered_acc_stage1_ = raw_dyn_g;
            filtered_acc_ = raw_dyn_g;
            prev1_acc_ = raw_dyn_g;
            prev2_acc_ = raw_dyn_g;
            win_acc_max_ = raw_dyn_g;
            win_acc_min_ = raw_dyn_g;
            gz_ema_deg_s_ = std::abs(imu.gz_deg_s);
            has_prev_acc_ = true;
        } else {
            // 2-stage cascaded EMA (~4.3Hz cutoff @ 50Hz): preserves real gentle waist gait peaks (+0.06~0.20g)
            // while crushing >12Hz hand tremor / cane tap double-peaks.
            constexpr double kAlpha = 0.42;
            filtered_acc_stage1_ = kAlpha * raw_dyn_g + (1.0 - kAlpha) * filtered_acc_stage1_;
            filtered_acc_ = kAlpha * filtered_acc_stage1_ + (1.0 - kAlpha) * filtered_acc_;
            gz_ema_deg_s_ = 0.15 * std::abs(imu.gz_deg_s) + 0.85 * gz_ema_deg_s_;
        }
        out.filtered_accel_mag_g = filtered_acc_;

        const double eff_yaw_deg = normalizeRawYawDeg(imu);
        const bool is_android_9axis = (imu.source == ImuSource::AndroidPhoneImu);

        double dyaw_rad = 0.0;
        if (!has_prev_imu_) {
            has_prev_imu_ = true;
            prev_imu_ts_ms_ = imu.timestamp_ms;
            prev_raw_yaw_deg_ = eff_yaw_deg;
            prev_imu_source_ = imu.source;

            // Auto-align on first real IMU packet when:
            //  1) explicit NaN deferred alignment was requested, OR
            //  2) caller's calibration raw yaw differs by >10 deg from the first real frame
            //     (covers uninitialized 0.0 at startup, un-negated Android CW calibration yaw,
            //      or cross-sensor last_imu_yaw_deg_ pollution when both Hi3861 & Android are online).
            const bool first_frame_mismatch =
                std::abs(RadToDeg(WrapToPi(DegToRad(eff_yaw_deg - calibrated_raw_yaw_deg_)))) > 10.0;
            const bool android_raw_cal =
                is_android_9axis && config_.android_yaw_clockwise &&
                (std::abs(RadToDeg(WrapToPi(DegToRad(imu.yaw_deg - calibrated_raw_yaw_deg_)))) <= 10.0);

            if (align_yaw_on_next_imu_ || first_frame_mismatch || android_raw_cal) {
                yaw_offset_rad_ = WrapToPi(pose_.walk_yaw_rad - DegToRad(eff_yaw_deg));
                align_yaw_on_next_imu_ = false;
                return 0.0;
            }
            const double direct_yaw = WrapToPi(DegToRad(eff_yaw_deg) + yaw_offset_rad_);
            dyaw_rad = WrapToPi(direct_yaw - pose_.sensor_yaw_rad);
            pose_.sensor_yaw_rad = direct_yaw;
            pose_.walk_yaw_rad = direct_yaw;
            return dyaw_rad;
        }

        // Bumpless re-anchor when IMU source switches (e.g. Hi3861 <-> Android) or clock domain jumps/reboots
        if (imu.source != prev_imu_source_ ||
            imu.timestamp_ms < prev_imu_ts_ms_ ||
            (imu.timestamp_ms - prev_imu_ts_ms_) > 2000) {
            prev_imu_source_ = imu.source;
            prev_imu_ts_ms_ = imu.timestamp_ms;
            prev_raw_yaw_deg_ = eff_yaw_deg;
            yaw_offset_rad_ = WrapToPi(pose_.walk_yaw_rad - DegToRad(eff_yaw_deg));
            has_prev_acc_ = false;
            has_last_step_ = false;
            stationary_ms_ = 0;
            return 0.0;
        }

        const uint64_t dt_ms = imu.timestamp_ms - prev_imu_ts_ms_;
        const double dt_s = (dt_ms > 0 && dt_ms <= 500) ? (static_cast<double>(dt_ms) / 1000.0) : 0.0;
        const double raw_dyaw_deg = RadToDeg(WrapToPi(DegToRad(eff_yaw_deg - prev_raw_yaw_deg_)));
        prev_imu_ts_ms_ = imu.timestamp_ms;
        prev_raw_yaw_deg_ = eff_yaw_deg;

        // 9-axis Android TYPE_ROTATION_VECTOR is already bias-compensated by OS sensor fusion;
        // do not apply 6-axis ZUPT gyro-bias subtraction to it.
        const bool run_zupt = config_.enable_zupt_gyro_calibration && !is_android_9axis;

        const double inst_rate_deg_s = (dt_s > 1e-4) ? (raw_dyaw_deg / dt_s) : 0.0;
        const bool kinematically_still =
            (std::abs(raw_dyn_g) < 0.045) &&
            (std::abs(imu.gz_deg_s) < 2.5) &&
            (std::abs(inst_rate_deg_s) < 2.5);
        const bool is_stationary =
            (hint_activity == GaitActivity::Stop && std::abs(imu.gz_deg_s) < 5.0) ||
            (hint_activity == GaitActivity::Unknown && kinematically_still);

        if (run_zupt && is_stationary && dt_s > 1e-4) {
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
            if (run_zupt && dt_s > 1e-4) {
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
     * @brief Static-wall-only traversability check for localization particles & pose recovery.
     * Temporary radar obstacles MUST block A* path planning, NEVER trap/freeze PDR localization!
     */
    bool isStaticallyTraversable(const IGridMapEngine& map, double x_m, double y_m) const {
        if (map.isTraversable(x_m, y_m)) return true;
        // Fast reject if no temporal obstacles exist: any non-traversable cell is strictly a static wall/inflation cell.
        if (map.activeTemporalObstacles().empty()) return false;
        const auto& px = map.rawStaticPixels();
        const auto meta = map.metaInfo();
        const GridIndex g = map.worldToGrid(x_m, y_m);
        if (g.col < 0 || g.col >= meta.width_px || g.row < 0 || g.row >= meta.height_px || px.empty()) {
            return false;
        }
        if (px[static_cast<size_t>(g.row) * meta.width_px + g.col] < 250) {
            return false;
        }
        const double static_r = config_.inflation_core_radius_m;
        const int rad = static_cast<int>(std::ceil(static_r / std::max(1e-3, meta.resolution_m)));
        const double r2 = static_r * static_r;
        for (int dr = -rad; dr <= rad; ++dr) {
            const int r = g.row + dr;
            if (r < 0 || r >= meta.height_px) continue;
            for (int dc = -rad; dc <= rad; ++dc) {
                const int c = g.col + dc;
                if (c < 0 || c >= meta.width_px) continue;
                const double d2 = (dc * dc + dr * dr) * meta.resolution_m * meta.resolution_m;
                if (d2 <= r2 && px[static_cast<size_t>(r) * meta.width_px + c] < 250) {
                    return false;
                }
            }
        }
        return true;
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
        if (!isStaticallyTraversable(map, p_back.x_m, p_back.y_m) ||
            !isStaticallyTraversable(map, p_fwd.x_m, p_fwd.y_m)) {
            return 1.0;
        }

        double best_err_rad = 1e9;
        int smooth_wall_sides = 0;
        for (double side_sign : {1.0, -1.0}) {
            const double lat_ang = WrapToPi(p.yaw_rad + side_sign * (kPi * 0.5));
            const double d_b = map.raycastStaticWallDist(p_back, lat_ang, 2.6);
            const double d_f = map.raycastStaticWallDist(p_fwd, lat_ang, 2.6);
            // Smooth continuous wall segment: both hit within 2.3m and slope < ~10.4 deg
            if (d_b < 2.30 && d_f < 2.30 && std::abs(d_b - d_f) < 0.22) {
                const double slope_err = std::abs(std::atan2(d_b - d_f, 2.0 * kHalfBase));
                if (slope_err < best_err_rad) {
                    best_err_rad = slope_err;
                }
                ++smooth_wall_sides;
            }
        }
        if (smooth_wall_sides == 0) return 1.0;
        // True two-sided corridor uses stronger alignment prior; single side wall in an open room uses softer floor
        constexpr double kSigmaRad = 0.055;  // ~3.1 deg
        const double p_align = std::exp(-0.5 * (best_err_rad / kSigmaRad) * (best_err_rad / kSigmaRad));
        return (smooth_wall_sides >= 2) ? (0.75 * p_align + 0.25) : (0.45 * p_align + 0.55);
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

        const bool unaligned_open_mode =
            (config_.radar_mount_mode == RadarMountMode::IndependentUnaligned) ||
            (prev_imu_source_ == ImuSource::AndroidPhoneImu);

        const double conf_scale = 1.25 - 0.40 * std::clamp(step_conf, 0.4, 1.0);
        const double len_sigma = unaligned_open_mode ? 0.022 : (0.032 * conf_scale);
        const double yaw_sigma = unaligned_open_mode ? 0.014 : (0.028 * conf_scale);
        const double max_bias_step = unaligned_open_mode ? 0.010 : 0.055;
        std::normal_distribution<double> n_len(0.0, len_sigma);
        std::normal_distribution<double> n_yaw(0.0, yaw_sigma);
        std::normal_distribution<double> n_bias_rw(0.0, unaligned_open_mode ? std::min(0.0020, bias_jit_std) : bias_jit_std);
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
                    -max_bias_step, max_bias_step);
                p.stride_scale = std::clamp(
                    kLwA * p.stride_scale + (1.0 - kLwA) * mean_scale + sgn * ds,
                    unaligned_open_mode ? 0.88 : 0.78,
                    unaligned_open_mode ? 1.12 : 1.25);
                p.yaw_rad = WrapToPi(p.yaw_rad + p.yaw_bias_rad_per_step + sgn * dy);
                const double L = std::clamp(est_step_len_m * p.stride_scale + sgn * dl, 0.15, 1.05);

                const Point2M from{p.x_m, p.y_m};
                const Point2M to{
                    p.x_m + L * std::cos(p.yaw_rad),
                    p.y_m + L * std::sin(p.yaw_rad)
                };

                if (isStaticallyTraversable(map, to.x_m, to.y_m) &&
                    map.isSegmentCollisionFree(from, to, /*check_temporal_obs=*/false)) {
                    p.x_m = to.x_m;
                    p.y_m = to.y_m;
                    p.alive = true;
                    const GridIndex g = map.worldToGrid(to.x_m, to.y_m);
                    const double raw_pen = map.traversalPenaltyCost(g.col, g.row);
                    // Never let temporary radar obstacles (penalty >= 1e8) push localization particles sideways.
                    const double pen = (raw_pen >= 1e8) ? 0.0 : raw_pen;
                    // Smooth corridor clearance prior without blocking narrow doorways
                    p.weight *= std::exp(-0.22 * std::min(pen, 4.5));
                    if (config_.enable_corridor_heading_aid && walking_straight) {
                        p.weight *= corridorHeadingLikelihood(p, map);
                    }
                    if (android_anchor_active_) {
                        // Heavy-tailed magnetic-anchor prior suppresses residual gyro drift even in open halls
                        // while 0.35 floor guarantees walls/radar override minor magnetic biases.
                        const double err_mag = WrapToPi(p.yaw_rad - latest_android_map_yaw_rad_);
                        constexpr double kMagSigmaRad = 0.14;  // ~8 deg
                        const double p_mag = std::exp(-0.5 * (err_mag / kMagSigmaRad) * (err_mag / kMagSigmaRad));
                        p.weight *= (0.65 * p_mag + 0.35);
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

    bool processRadarAndMaybeUpdateParticles(const ImuSample& imu,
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
        //    ONLY apply when the radar pointing axis is rigidly aligned with the IMU heading
        //    (NEVER when IndependentUnaligned, AndroidPhoneImu, or off-axis wide-FOV azimuth > 10 deg,
        //    which otherwise collapses & teleports the particle cloud on desks/chairs/corners!).
        const bool radar_aligned_to_heading =
            (config_.radar_mount_mode != RadarMountMode::IndependentUnaligned) &&
            (imu.source != ImuSource::AndroidPhoneImu) &&
            (std::abs(radar.azimuth_deg) <= 10.0);
        const bool motion_or_turn = !has_radar_update_ || just_stepped || (accum_radar_dyaw_rad_ >= DegToRad(8.0));

        bool updated = false;
        if (config_.enable_radar_localization_aid &&
            radar_aligned_to_heading &&
            !particles_.empty() &&
            motion_or_turn &&
            (validity == RadarValidity::ValidObstacle || validity == RadarValidity::ValidClear)) {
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
            const double obs_yaw = WrapToPi(pose_.sensor_yaw_rad - DegToRad(radar.azimuth_deg));
            const double wall_dist = map.raycastStaticWallDist(
                Point2M{pose_.x_m, pose_.y_m}, obs_yaw);
            if (horiz_m <= config_.dynamic_obs_trigger_dist_m && horiz_m < wall_dist - 0.45) {
                out.detected_dynamic_obstacle = DetectedObstacle{
                    pose_.x_m + horiz_m * std::cos(obs_yaw),
                    pose_.y_m + horiz_m * std::sin(obs_yaw),
                    horiz_m
                };
            }
        }
        return updated;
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
            // Mild Liu-West roughening jitter only if target cell remains statically traversable
            const double jx = c.x_m + rough_xy(rng_);
            const double jy = c.y_m + rough_xy(rng_);
            if (isStaticallyTraversable(map, jx, jy)) {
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
        std::normal_distribution<double> n_xy(0.0, 0.08);
        std::normal_distribution<double> n_yaw(0.0, DegToRad(4.0));
        std::normal_distribution<double> n_scale(1.0, 0.06);
        std::normal_distribution<double> n_bias(0.0, 0.010);

        for (auto& p : particles_) {
            double px = sx;
            double py = sy;
            for (int tries = 0; tries < 6; ++tries) {
                const double tx = sx + n_xy(rng_);
                const double ty = sy + n_xy(rng_);
                if (isStaticallyTraversable(map, tx, ty)) {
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

        // Wall-safe posterior guard: if bimodal mean lands inside a static obstacle (e.g. split around a central table),
        // pick the statically traversable cluster closest to the previous pose rather than jumping to an arbitrary outlier.
        if (!isStaticallyTraversable(map, mx, my)) {
            size_t anchor_i = best_i;
            double best_score = -1.0;
            for (size_t i = 0; i < particles_.size(); ++i) {
                const auto& p = particles_[i];
                if (!p.alive || !isStaticallyTraversable(map, p.x_m, p.y_m)) continue;
                const double dist = std::hypot(p.x_m - pose_.x_m, p.y_m - pose_.y_m);
                const double score = p.weight * std::exp(-0.5 * (dist / 0.65) * (dist / 0.65));
                if (score > best_score) {
                    best_score = score;
                    anchor_i = i;
                }
            }
            const auto& anchor = particles_[anchor_i];
            double cx = 0.0, cy = 0.0, cw = 0.0;
            for (const auto& p : particles_) {
                if (!p.alive) continue;
                if (std::hypot(p.x_m - anchor.x_m, p.y_m - anchor.y_m) <= 0.60) {
                    cx += p.weight * p.x_m;
                    cy += p.weight * p.y_m;
                    cw += p.weight;
                }
            }
            if (cw > 1e-9 && isStaticallyTraversable(map, cx / cw, cy / cw)) {
                mx = cx / cw;
                my = cy / cw;
            } else {
                mx = anchor.x_m;
                my = anchor.y_m;
            }
        }

        pose_.x_m = mx;
        pose_.y_m = my;
        const bool unaligned_open_mode =
            (config_.radar_mount_mode == RadarMountMode::IndependentUnaligned) ||
            (prev_imu_source_ == ImuSource::AndroidPhoneImu);
        if (unaligned_open_mode) {
            // In standalone open-room mode without aligned wall-ranging radar, keep heading tightly anchored
            // to the real physical IMU heading so particle wall-grazing cannot yank the user's arrow sideways.
            const double yaw_corr = std::clamp(WrapToPi(myaw - pose_.sensor_yaw_rad), -DegToRad(3.0), DegToRad(3.0));
            const double damped_yaw = WrapToPi(pose_.sensor_yaw_rad + 0.35 * yaw_corr);
            pose_.walk_yaw_rad = damped_yaw;
            pose_.sensor_yaw_rad = damped_yaw;
        } else {
            pose_.walk_yaw_rad = myaw;
            pose_.sensor_yaw_rad = myaw;
        }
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

        if (isStaticallyTraversable(map, cand_pt.x_m, cand_pt.y_m) &&
            map.isSegmentCollisionFree(prev_pt, cand_pt, /*check_temporal_obs=*/false)) {
            pose_.x_m = cand_pt.x_m;
            pose_.y_m = cand_pt.y_m;
            return;
        }

        // Tangential wall-sliding: if walking slightly oblique grazes a desk/wall edge, slide smoothly
        // along the open aisle instead of locking the user's dot dead in place!
        for (double deg : {20.0, -20.0, 35.0, -35.0, 50.0, -50.0, 65.0, -65.0}) {
            const double delta = DegToRad(deg);
            const double proj_len = step_len_m * std::cos(delta);
            const double slide_ang = WrapToPi(pose_.walk_yaw_rad + delta);
            const Point2M slide_pt{
                prev_pt.x_m + proj_len * std::cos(slide_ang),
                prev_pt.y_m + proj_len * std::sin(slide_ang)
            };
            if (isStaticallyTraversable(map, slide_pt.x_m, slide_pt.y_m) &&
                map.isSegmentCollisionFree(prev_pt, slide_pt, /*check_temporal_obs=*/false)) {
                pose_.x_m = slide_pt.x_m;
                pose_.y_m = slide_pt.y_m;
                pose_.map_clamped = true;
                return;
            }
        }

        Point2M best_pt = prev_pt;
        for (double frac : {0.6, 0.3}) {
            const Point2M try_pt{
                prev_pt.x_m + frac * (cand_pt.x_m - prev_pt.x_m),
                prev_pt.y_m + frac * (cand_pt.y_m - prev_pt.y_m)
            };
            if (isStaticallyTraversable(map, try_pt.x_m, try_pt.y_m) &&
                map.isSegmentCollisionFree(prev_pt, try_pt, false)) {
                best_pt = try_pt;
                break;
            }
        }
        const Point2M snapped = map.snapToNearestSafePoint(best_pt);
        if (isStaticallyTraversable(map, snapped.x_m, snapped.y_m) &&
            map.isSegmentCollisionFree(prev_pt, snapped, false)) {
            pose_.x_m = snapped.x_m;
            pose_.y_m = snapped.y_m;
        } else {
            pose_.x_m = best_pt.x_m;
            pose_.y_m = best_pt.y_m;
        }
        pose_.map_clamped = true;
    }

    bool detectLegacyPeakStep(const ImuSample& imu, double& step_len_m) {
        const double acc_mag_g = std::sqrt(
            imu.ax_g * imu.ax_g + imu.ay_g * imu.ay_g + imu.az_g * imu.az_g);
        if (acc_mag_g < 0.20) {
            return false;
        }
        if (has_last_step_ && imu.timestamp_ms < last_step_ts_ms_) {
            has_last_step_ = false;
        }

        // Exponentially decay peak/valley envelope toward current signal (tau ~0.8s @ 50Hz)
        // so an old bump/drop never latches win_acc_min_ forever and triggers ghost steps later.
        constexpr double kEnvDecay = 0.025;
        win_acc_max_ = std::max(filtered_acc_, win_acc_max_ + kEnvDecay * (filtered_acc_ - win_acc_max_));
        win_acc_min_ = std::min(filtered_acc_, win_acc_min_ + kEnvDecay * (filtered_acc_ - win_acc_min_));

        // Calibrated on real waist JY61P walks (S01 walk + slow_walk + stop + turn):
        // real gentle indoor steps reach +0.06~0.20g peak with -0.015~-0.04g trough.
        constexpr double kPeakThresholdG = 0.055;
        constexpr double kMinValleyG = -0.012;
        constexpr double kMinPeakToValleyG = 0.095;
        constexpr uint64_t kMinStepIntervalMs = 380;

        const bool is_local_peak = (prev1_acc_ > prev2_acc_) && (prev1_acc_ >= filtered_acc_);
        const bool refractory_ok = !has_last_step_ ||
            (imu.timestamp_ms >= last_step_ts_ms_ && (imu.timestamp_ms - last_step_ts_ms_) >= kMinStepIntervalMs);
        const bool not_turning_or_handling =
            (std::abs(imu.gz_deg_s) <= 85.0) && (gz_ema_deg_s_ <= 55.0) && (acc_mag_g <= 2.30);

        bool triggered = false;
        if (is_local_peak &&
            prev1_acc_ >= kPeakThresholdG &&
            win_acc_min_ <= kMinValleyG &&
            (win_acc_max_ - win_acc_min_) >= kMinPeakToValleyG &&
            refractory_ok &&
            not_turning_or_handling) {
            // Weinberg formula uses acceleration in m/s^2 (1g = 9.80665 m/s^2); indoor cautious factor 0.92
            const double span_g = std::max(0.08, win_acc_max_ - win_acc_min_);
            const double span_mps2 = span_g * 9.80665;
            step_len_m = std::clamp(config_.weinberg_k * 0.92 * std::pow(span_mps2, 0.25), 0.30, 0.78);
            win_acc_max_ = filtered_acc_;
            win_acc_min_ = filtered_acc_;
            triggered = true;
        }

        prev2_acc_ = prev1_acc_;
        prev1_acc_ = filtered_acc_;
        return triggered;
    }

    double androidRawToCcwRad(double yaw_deg) const {
        return WrapToPi(DegToRad(config_.android_yaw_clockwise ? -yaw_deg : yaw_deg));
    }

    void ingestAndroidImuSample(const ImuSample& android_imu) {
        const double cur_ccw = androidRawToCcwRad(android_imu.yaw_deg);
        const double raw_dyn_g = std::sqrt(
            android_imu.ax_g * android_imu.ax_g +
            android_imu.ay_g * android_imu.ay_g +
            android_imu.az_g * android_imu.az_g) - 1.0;

        if (!android_has_prev_acc_) {
            android_filtered_acc_ = raw_dyn_g;
            android_prev1_acc_ = raw_dyn_g;
            android_prev2_acc_ = raw_dyn_g;
            android_win_acc_max_ = raw_dyn_g;
            android_win_acc_min_ = raw_dyn_g;
            android_recent_dyn_g_ = std::abs(raw_dyn_g);
            android_has_prev_acc_ = true;
        } else {
            constexpr double kAlpha = 0.30;
            android_filtered_acc_ = kAlpha * raw_dyn_g + (1.0 - kAlpha) * android_filtered_acc_;
            android_recent_dyn_g_ = std::max(std::abs(android_filtered_acc_), 0.85 * android_recent_dyn_g_);
        }

        if (!has_android_imu_) {
            has_android_imu_ = true;
            prev_android_ts_ms_ = android_imu.timestamp_ms;
            prev_android_ccw_rad_ = cur_ccw;
            android_yaw_offset_rad_ = WrapToPi(pose_.walk_yaw_rad - cur_ccw);
            latest_android_map_yaw_rad_ = pose_.walk_yaw_rad;
            smooth_android_map_yaw_rad_ = pose_.walk_yaw_rad;
            latest_android_dyaw_rad_ = 0.0;
            latest_android_smooth_dyaw_rad_ = 0.0;
            latest_android_dt_ms_ = 20;
        } else {
            const uint64_t dt_ms = (android_imu.timestamp_ms > prev_android_ts_ms_)
                ? (android_imu.timestamp_ms - prev_android_ts_ms_) : 0;
            const double new_map_yaw = WrapToPi(cur_ccw + android_yaw_offset_rad_);
            const double prev_smooth = smooth_android_map_yaw_rad_;
            // Circular low-pass filter for noise-robust rate gating; unlagged delta preserved for fallback tracking
            constexpr double kSmoothAlpha = 0.25;
            smooth_android_map_yaw_rad_ = WrapToPi(
                prev_smooth + kSmoothAlpha * WrapToPi(new_map_yaw - prev_smooth));
            if (dt_ms > 0 && dt_ms <= 500) {
                latest_android_dyaw_rad_ = WrapToPi(
                    latest_android_dyaw_rad_ + WrapToPi(cur_ccw - prev_android_ccw_rad_));
                latest_android_smooth_dyaw_rad_ = WrapToPi(
                    latest_android_smooth_dyaw_rad_ + WrapToPi(smooth_android_map_yaw_rad_ - prev_smooth));
                latest_android_dt_ms_ = dt_ms;
            }
            prev_android_ts_ms_ = android_imu.timestamp_ms;
            prev_android_ccw_rad_ = cur_ccw;
            latest_android_map_yaw_rad_ = new_map_yaw;
        }

        latest_android_sample_ = android_imu;
        android_ingested_since_update_ = true;
    }

    bool detectAndroidFallbackPeakStep(const ImuSample& imu, double& step_len_m) {
        android_win_acc_max_ = std::max(android_win_acc_max_, android_filtered_acc_);
        android_win_acc_min_ = std::min(android_win_acc_min_, android_filtered_acc_);

        constexpr double kPeakThresholdG = 0.15;
        constexpr double kMinPeakToValleyG = 0.20;
        constexpr uint64_t kMinStepIntervalMs = 280;

        const bool is_local_peak = (android_prev1_acc_ > android_prev2_acc_) &&
                                   (android_prev1_acc_ >= android_filtered_acc_);
        const bool refractory_ok = !has_last_android_step_ ||
            (imu.timestamp_ms >= last_android_step_ts_ms_ &&
             (imu.timestamp_ms - last_android_step_ts_ms_) >= kMinStepIntervalMs);

        bool triggered = false;
        if (is_local_peak &&
            android_prev1_acc_ >= kPeakThresholdG &&
            (android_win_acc_max_ - android_win_acc_min_) >= kMinPeakToValleyG &&
            refractory_ok) {
            const double span = std::max(0.05, android_win_acc_max_ - android_win_acc_min_);
            if (has_primary_step_len_) {
                // Transfer learned user stride length from primary JY61P/DL gait before dropout
                const double amp_mod = std::clamp(std::pow(span / 0.52, 0.25), 0.78, 1.22);
                step_len_m = std::clamp(recent_primary_step_len_m_ * amp_mod, 0.30, 0.90);
            } else {
                step_len_m = std::clamp(config_.weinberg_k * std::pow(span, 0.25), 0.30, 0.90);
            }
            android_win_acc_max_ = android_filtered_acc_;
            android_win_acc_min_ = android_filtered_acc_;
            triggered = true;
        }

        android_prev2_acc_ = android_prev1_acc_;
        android_prev1_acc_ = android_filtered_acc_;
        return triggered;
    }

    void validateRadarRaw(const ImuSample& imu,
                          const RadarSample& radar,
                          RadarValidity& out_validity,
                          double& out_horiz_m) const {
        RadarMountMode mode = config_.radar_mount_mode;
        if (imu.source == ImuSource::AndroidPhoneImu) {
            // Android tablet pitch does not represent cane/waist radar pitch!
            mode = RadarMountMode::IndependentUnaligned;
        } else if (imu.source == ImuSource::WaistExternalImu &&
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
            const double obs_yaw = WrapToPi(pose_.sensor_yaw_rad - DegToRad(radar.azimuth_deg));
            const double wall_dist = map.raycastStaticWallDist(
                Point2M{pose_.x_m, pose_.y_m}, obs_yaw);
            if (horiz_m <= config_.dynamic_obs_trigger_dist_m && horiz_m < wall_dist - 0.45) {
                out.detected_dynamic_obstacle = DetectedObstacle{
                    pose_.x_m + horiz_m * std::cos(obs_yaw),
                    pose_.y_m + horiz_m * std::sin(obs_yaw),
                    horiz_m
                };
            }
        }
    }

    AlgorithmConfig config_;
    PoseEstimate pose_;
    double yaw_offset_rad_{0.0};
    double prev_raw_yaw_deg_{0.0};
    double calibrated_raw_yaw_deg_{0.0};
    bool align_yaw_on_next_imu_{false};
    bool has_prev_imu_{false};
    uint64_t prev_imu_ts_ms_{0};
    ImuSource prev_imu_source_{ImuSource::CaneExternalImu};

    double gyro_z_bias_deg_s_{0.0};
    uint64_t stationary_ms_{0};
    uint64_t zupt_sample_count_{0};
    double gravity_mag_g_{1.0};

    bool has_prev_acc_{false};
    double filtered_acc_stage1_{0.0};
    double filtered_acc_{0.0};
    double prev1_acc_{0.0};
    double prev2_acc_{0.0};
    double win_acc_max_{0.0};
    double win_acc_min_{0.0};
    double gz_ema_deg_s_{0.0};
    uint64_t last_step_ts_ms_{0};
    bool has_last_step_{false};
    uint64_t last_android_step_ts_ms_{0};
    bool has_last_android_step_{false};
    uint64_t last_radar_update_ms_{0};
    bool has_radar_update_{false};
    double accum_radar_dyaw_rad_{0.0};
    double recent_turn_abs_rad_{0.0};

    std::mt19937 rng_;
    std::vector<Particle> particles_;

    // Dual-IMU fusion state (External JY61P + Android 9-axis ImuCollector)
    bool has_android_imu_{false};
    bool android_ingested_since_update_{false};
    ImuSample latest_android_sample_{};
    double android_yaw_offset_rad_{0.0};
    double prev_android_ccw_rad_{0.0};
    uint64_t prev_android_ts_ms_{0};
    double latest_android_map_yaw_rad_{0.0};
    double smooth_android_map_yaw_rad_{0.0};
    double smooth_jy_map_yaw_rad_{0.0};
    double latest_android_dyaw_rad_{0.0};
    double latest_android_smooth_dyaw_rad_{0.0};
    uint64_t latest_android_dt_ms_{0};

    bool android_has_prev_acc_{false};
    double android_filtered_acc_{0.0};
    double android_prev1_acc_{0.0};
    double android_prev2_acc_{0.0};
    double android_win_acc_max_{0.0};
    double android_win_acc_min_{0.0};
    double android_recent_dyn_g_{0.0};
    double recent_primary_step_len_m_{0.60};
    bool has_primary_step_len_{false};

    uint64_t jy61p_stale_ms_{0};
    uint64_t android_stale_ms_{0};
    bool jy61p_was_offline_{false};
    bool android_was_offline_{false};
    uint64_t mag_cooldown_ms_{0};
    uint64_t android_clean_ms_{0};
    bool android_anchor_active_{false};
    double ema_rate_diff_deg_s_{0.0};
    DualImuDiagnostics dual_diag_{};
};

std::unique_ptr<ILocalizationEngine> CreateLocalizationEngine(const AlgorithmConfig& cfg) {
    return std::make_unique<PdrMapMatcher>(cfg);
}

}  // namespace pathguard
