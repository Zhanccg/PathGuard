#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <optional>
#include <random>
#include <string>
#include <vector>
#include "pathguard/core_interfaces.h"

namespace {

using namespace pathguard;

struct WalkResult {
    double mean_err_m{0.0};
    double final_err_m{0.0};
    double hit_05_pct{0.0};
    double hit_03_pct{0.0};
    int mag_detected_frames{0};
    int fallback_frames{0};
};

// Helper: synthesize one 50Hz step pulse for legacy peak detector (25 frames = 500ms)
void SynthesizeStepAccel(int k, double& az_g) {
    // Clean gait vertical acceleration waveform with peak > 0.25g and valley < -0.18g
    const double phase = (2.0 * kPi * static_cast<double>(k)) / 25.0;
    az_g = 1.0 + 0.34 * std::sin(phase);
}

void TestAndroidClockwiseSignAlignment(const IGridMapEngine& map) {
    AlgorithmConfig cfg{};
    cfg.radar_mount_mode = RadarMountMode::WaistHorizontal;
    cfg.step_source = StepInputSource::DeepLearningGait;
    cfg.android_yaw_clockwise = true;  // Android SensorManager.getOrientation(): CW positive!
    cfg.enable_particle_filter = true;

    auto loc = CreateLocalizationEngine(cfg);
    // Start at L-corridor corner (13.5, 1.5), facing East (0 deg CCW)
    loc->resetAndCalibrate(13.5, 1.5, 0.0, 0.0);

    // Feed ONLY Android IMU (AndroidImuFallback) turning LEFT 90 deg CCW -> Android azimuth goes 0 -> -90 deg!
    uint64_t ts = 1732680000000ULL;
    for (int f = 0; f <= 30; ++f) {
        ImuSample and_imu{};
        and_imu.source = ImuSource::AndroidPhoneImu;
        and_imu.timestamp_ms = ts;
        and_imu.az_g = 1.0;
        and_imu.yaw_deg = -3.0 * static_cast<double>(f);  // 0 -> -90 deg CW = +90 deg CCW!
        loc->updateWithDualImu(std::nullopt, and_imu, RadarSample{ts, 999, 0}, std::nullopt, map);
        ts += 20;
    }

    const PoseEstimate p = loc->currentPose();
    const double yaw_deg = RadToDeg(p.walk_yaw_rad);
    assert(std::abs(yaw_deg - 90.0) < 3.0);  // Must face +Y (+90 deg), NOT -90 deg!
    std::cout << "[PASS] Test 1: Android CW azimuth sign alignment verified (yaw="
              << std::fixed << std::setprecision(2) << yaw_deg << " deg).\n";
}

WalkResult RunCorridorDualImuTrial(const IGridMapEngine& map,
                                   uint32_t seed,
                                   bool enable_android_imu,
                                   bool enable_particle_filter,
                                   bool enable_corridor_aid,
                                   bool enable_radar_aid,
                                   bool inject_mag_anomaly,
                                   bool inject_jy61p_dropout) {
    std::mt19937 rng(seed);
    std::normal_distribution<double> n_step_noise(0.0, 0.025);
    std::normal_distribution<double> n_jy_yaw_noise(0.0, 0.05);
    std::normal_distribution<double> n_and_yaw_noise(0.0, 1.2);  // realistic Android 9-axis heading jitter

    AlgorithmConfig cfg{};
    cfg.radar_mount_mode = RadarMountMode::WaistHorizontal;
    cfg.step_source = StepInputSource::DeepLearningGait;
    cfg.enable_particle_filter = enable_particle_filter;
    cfg.enable_zupt_gyro_calibration = false;  // Stress-test: NO stationary ZUPT window!
    cfg.enable_corridor_heading_aid = enable_corridor_aid;
    cfg.enable_radar_localization_aid = enable_radar_aid;
    cfg.enable_dual_imu_fusion = enable_android_imu;
    cfg.android_yaw_clockwise = true;
    cfg.localization_rng_seed = seed + 77;

    auto loc = CreateLocalizationEngine(cfg);

    // L-corridor true trajectory: 19 steps East (1.5->13.47m) + 90 deg left turn + 8 steps North (1.5->6.54m)
    double tx = 1.50, ty = 1.50, tyaw = 0.0;
    loc->resetAndCalibrate(tx, ty, tyaw, 0.0);

    // Severe uncalibrated JY61P gyro drift: +1.8 deg/s (or -1.8 deg/s)
    const double drift_deg_s = (seed % 2 == 0) ? 1.8 : -1.8;
    double jy_raw_yaw_deg = 0.0;
    double true_yaw_deg = 0.0;
    uint64_t jy_ts = 1000;
    uint64_t and_ts = 1732680000000ULL;  // Different clock domain (Unix epoch ms)!

    double sum_err = 0.0;
    int hit_05 = 0, hit_03 = 0, eval_steps = 0;
    int mag_frames = 0, fb_frames = 0;

    const int total_steps = 27;
    for (int s = 0; s < total_steps; ++s) {
        // Turn 90 deg left before step 19
        const bool turning = (s == 19);
        const int frames_per_step = 25;  // 500ms per step @ 50Hz

        for (int k = 0; k < frames_per_step; ++k) {
            const double dt_s = 0.02;
            if (turning) {
                true_yaw_deg += 90.0 / static_cast<double>(frames_per_step);
                tyaw = DegToRad(true_yaw_deg);
            }
            jy_raw_yaw_deg += (turning ? (90.0 / frames_per_step) : 0.0) + drift_deg_s * dt_s + n_jy_yaw_noise(rng);

            const bool jy_dropped = inject_jy61p_dropout && (s >= 7 && s <= 12);
            // Simulate arbitrary JY61P yaw jump on hardware reboot when reconnecting at s==13
            if (inject_jy61p_dropout && s == 13 && k == 0) {
                jy_raw_yaw_deg += 123.4;
            }

            std::optional<ImuSample> jy_opt;
            if (!jy_dropped) {
                ImuSample jy{};
                jy.source = ImuSource::WaistExternalImu;
                jy.timestamp_ms = jy_ts;
                SynthesizeStepAccel(k, jy.az_g);
                jy.pitch_deg = 0.0;
                jy.yaw_deg = jy_raw_yaw_deg;
                jy.gz_deg_s = drift_deg_s;
                jy_opt = jy;
            }

            std::optional<ImuSample> and_opt;
            if (enable_android_imu) {
                ImuSample an{};
                an.source = ImuSource::AndroidPhoneImu;
                an.timestamp_ms = and_ts;
                SynthesizeStepAccel(k, an.az_g);
                an.pitch_deg = -25.0;  // Tilted tablet in hand!
                // True Android azimuth is CW (-true_yaw_deg) + arbitrary magnetic north offset (37 deg)
                double mag_bias = 0.0;
                if (inject_mag_anomaly && s >= 8 && s <= 14) {
                    mag_bias = 35.0;  // Sudden +35 deg elevator/steel-door magnetic disturbance!
                }
                an.yaw_deg = 37.0 - true_yaw_deg + mag_bias + n_and_yaw_noise(rng);
                and_opt = an;
            }

            // Advance ground truth at step completion frame (k == 12)
            std::optional<GaitModelOutput> gait_opt;
            if (!jy_dropped) {
                GaitModelOutput g{};
                g.timestamp_ms = jy_ts;
                g.activity = turning ? GaitActivity::Turn : GaitActivity::Walk;
                g.stream_valid = true;
                g.confidence = 0.95;
                if (!turning && k == 12) {
                    const double true_L = 0.63;
                    tx += true_L * std::cos(tyaw);
                    ty += true_L * std::sin(tyaw);
                    g.step_event = true;
                    g.estimated_step_length_m = true_L + n_step_noise(rng);
                }
                gait_opt = g;
            } else if (!turning && k == 12) {
                // Ground truth still advances while JY61P is dropped (Android fallback tracks it!)
                const double true_L = 0.63;
                tx += true_L * std::cos(tyaw);
                ty += true_L * std::sin(tyaw);
            }

            // Simulated static wall radar reading
            RadarSample rad{jy_ts, 999, 0};
            if (enable_radar_aid && !jy_dropped) {
                const double d_wall = map.raycastStaticWallDist(Point2M{tx, ty}, tyaw, 6.0);
                if (d_wall < 5.0) {
                    rad.dist_cm = static_cast<uint16_t>(std::clamp(d_wall * 100.0, 20.0, 500.0));
                    rad.state = 2;
                }
            }

            const LocalizationOutput out = loc->updateWithDualImu(jy_opt, and_opt, rad, gait_opt, map);
            if (out.dual_imu.magnetic_disturbance_detected) mag_frames += 1;
            if (out.dual_imu.mode == DualImuFusionMode::AndroidImuFallback) fb_frames += 1;

            if (!turning && k == 24) {
                const double err = std::hypot(out.pose.x_m - tx, out.pose.y_m - ty);
                sum_err += err;
                if (err <= 0.50) hit_05 += 1;
                if (err <= 0.30) hit_03 += 1;
                eval_steps += 1;
            }

            jy_ts += 20;
            and_ts += 20;
        }
    }

    WalkResult res{};
    const PoseEstimate end_p = loc->currentPose();
    res.mean_err_m = (eval_steps > 0) ? (sum_err / eval_steps) : 0.0;
    res.final_err_m = std::hypot(end_p.x_m - tx, end_p.y_m - ty);
    res.hit_05_pct = (eval_steps > 0) ? (100.0 * hit_05 / eval_steps) : 0.0;
    res.hit_03_pct = (eval_steps > 0) ? (100.0 * hit_03 / eval_steps) : 0.0;
    res.mag_detected_frames = mag_frames;
    res.fallback_frames = fb_frames;
    return res;
}

void TestDualImuBenchmarks(const IGridMapEngine& map) {
    constexpr int kTrials = 20;
    double jy_only_err = 0.0, jy_only_hit05 = 0.0;
    double dual_err = 0.0, dual_hit05 = 0.0;

    // A) Pure heading-drift stress test (single-point open-space PDR, NO ZUPT, NO wall/radar aid, +-1.8 deg/s drift):
    //    Demonstrates pure Dual-IMU complementary heading anchoring in wide open halls with no walls!
    int clean_false_mag_flags = 0;
    for (int t = 0; t < kTrials; ++t) {
        const auto r_jy = RunCorridorDualImuTrial(map, 1000 + t, false, false, false, false, false, false);
        const auto r_du = RunCorridorDualImuTrial(map, 1000 + t, true, false, false, false, false, false);
        jy_only_err += r_jy.mean_err_m;
        jy_only_hit05 += r_jy.hit_05_pct;
        dual_err += r_du.mean_err_m;
        dual_hit05 += r_du.hit_05_pct;
        clean_false_mag_flags += r_du.mag_detected_frames;
    }
    jy_only_err /= kTrials;
    jy_only_hit05 /= kTrials;
    dual_err /= kTrials;
    dual_hit05 /= kTrials;

    std::cout << std::fixed << std::setprecision(2)
              << "[BENCH A: Severe +-1.8deg/s drift, NO ZUPT, NO MCL/wall/radar aid (20 trials)]\n"
              << "  JY61P Only      : mean_err=" << jy_only_err << "m, <=0.5m=" << jy_only_hit05 << "%\n"
              << "  Dual-IMU Fused  : mean_err=" << dual_err << "m, <=0.5m=" << dual_hit05
              << "%, false_mag_flags=" << (clean_false_mag_flags / kTrials) << "/trial\n"
              << std::flush;
    assert(dual_err < jy_only_err * 0.45);
    assert(dual_hit05 > jy_only_hit05 + 35.0);
    assert(clean_false_mag_flags <= kTrials * 10);  // Near-zero false magnetic alarms under +-1.2 deg 50Hz jitter!

    // B) Full MCL-PDR + Dual-IMU vs Full MCL-PDR + Magnetic Anomaly Immunity (+35 deg steel door!)
    double full_dual_err = 0.0, full_dual_hit05 = 0.0;
    double mag_err = 0.0, mag_hit05 = 0.0;
    int total_mag_flags = 0;
    for (int t = 0; t < kTrials; ++t) {
        const auto r_clean = RunCorridorDualImuTrial(map, 2000 + t, true, true, true, true, false, false);
        const auto r_mag = RunCorridorDualImuTrial(map, 2000 + t, true, true, true, true, true, false);
        full_dual_err += r_clean.mean_err_m;
        full_dual_hit05 += r_clean.hit_05_pct;
        mag_err += r_mag.mean_err_m;
        mag_hit05 += r_mag.hit_05_pct;
        total_mag_flags += r_mag.mag_detected_frames;
    }
    full_dual_err /= kTrials;
    full_dual_hit05 /= kTrials;
    mag_err /= kTrials;
    mag_hit05 /= kTrials;

    std::cout << "[BENCH B: Full MCL-PDR + Dual-IMU & +35deg Magnetic Anomaly Immunity (20 trials)]\n"
              << "  Full Dual-IMU (clean)     : mean_err=" << full_dual_err << "m, <=0.5m=" << full_dual_hit05 << "%\n"
              << "  Full Dual-IMU (+35deg mag): mean_err=" << mag_err << "m, <=0.5m=" << mag_hit05
              << "%, mag_gated_frames=" << (total_mag_flags / kTrials) << "/trial\n"
              << std::flush;
    assert(full_dual_hit05 >= 96.0);
    assert(mag_hit05 >= 95.0);
    assert(total_mag_flags >= kTrials * 150);  // Must reliably detect & gate the 7-step (+35 deg) magnetic anomaly!

    // C) Mid-walk JY61P dropout (6 steps, boot-ms vs epoch-ms) -> bumpless Android fallback -> JY61P reboot reconnect!
    const auto r_fb = RunCorridorDualImuTrial(map, 3001, true, true, true, true, false, true);
    std::cout << "[BENCH C: JY61P Dropout (6 steps) -> Android Fallback -> JY61P Reboot Reconnect]\n"
              << "  mean_err=" << r_fb.mean_err_m << "m, final_err=" << r_fb.final_err_m
              << "m, <=0.5m=" << r_fb.hit_05_pct << "%, fallback_frames=" << r_fb.fallback_frames << "\n"
              << std::flush;
    assert(r_fb.fallback_frames >= 120);
    assert(r_fb.mean_err_m < 0.45);

    // D) Both IMU sources offline -> nav_paused = true safely
    AlgorithmConfig cfg{};
    auto loc = CreateLocalizationEngine(cfg);
    loc->resetAndCalibrate(1.5, 1.5, 0.0, 0.0);
    const auto out_both_off = loc->updateWithDualImu(
        std::nullopt, std::nullopt, RadarSample{100, 999, 0}, std::nullopt, map);
    assert(out_both_off.nav_paused);
    assert(out_both_off.dual_imu.mode == DualImuFusionMode::BothUnavailable);
    std::cout << "[PASS] Dual-IMU benchmarks (drift suppression, mag immunity, bumpless failover, safety pause) ALL PASSED!\n";
}

void TestIndoorOutdoorAmapFusion(const IGridMapEngine& map) {
    // Chongqing anchor with rotated building map (+X axis at 63.5 deg CW from North)
    GeoAnchorConfig anchor{};
    anchor.enabled = true;
    anchor.anchor_map_x_m = 1.50;
    anchor.anchor_map_y_m = 1.50;
    anchor.anchor_lat_deg = 29.563010;
    anchor.anchor_lon_deg = 106.551550;
    anchor.map_x_azimuth_deg = 63.5;

    AlgorithmConfig cfg{};
    cfg.outdoor_enter_accuracy_m = 12.0;
    cfg.indoor_enter_accuracy_m = 25.0;
    cfg.env_switch_confirm_frames = 3;

    auto fusion = CreateIndoorOutdoorFusionEngine(anchor, cfg);
    fusion->addEntrancePortal(EntrancePortal{"door_west", "教学楼西门入口", 1.50, 1.50, 2.5, 0.0});

    // 1. Sub-millimeter round-trip Geo <-> Indoor Map coordinate transform
    const Point2M test_pts[] = {{1.50, 1.50}, {13.50, 6.50}, {-5.25, 1.50}, {8.50, -3.00}};
    for (const auto& pt : test_pts) {
        const GeoPoint g = fusion->indoorMapToGeo(pt.x_m, pt.y_m);
        const Point2M back = fusion->geoToIndoorMap(g.lat_deg, g.lon_deg);
        assert(std::hypot(pt.x_m - back.x_m, pt.y_m - back.y_m) < 1e-6);
    }
    std::cout << "[PASS] Test E1: Geo <-> Indoor Map ENU round-trip accuracy < 1e-6m.\n";

    // 2. Indoor noisy AMap (42m Wi-Fi error) MUST NOT drag indoor MCL-PDR by even 1 mm!
    LocalizationOutput indoor_loc{};
    indoor_loc.pose.x_m = 8.50;
    indoor_loc.pose.y_m = 1.50;
    indoor_loc.pose.walk_yaw_rad = 0.0;
    indoor_loc.pose.pos_std_m = 0.12;
    indoor_loc.radar_validity = RadarValidity::ValidObstacle;
    indoor_loc.radar_horiz_dist_m = 2.2;

    const GeoPoint noisy_geo = fusion->indoorMapToGeo(35.0, 22.0);
    AmapLocationSample noisy_amap{};
    noisy_amap.timestamp_ms = 1000;
    noisy_amap.lat_deg = noisy_geo.lat_deg;
    noisy_amap.lon_deg = noisy_geo.lon_deg;
    noisy_amap.accuracy_m = 42.0;
    noisy_amap.location_type = 5;  // Wi-Fi
    noisy_amap.valid = true;

    const auto f_in = fusion->update(indoor_loc, noisy_amap, map, nullptr);
    assert(f_in.env_mode == NavigationEnvironmentMode::Indoor);
    assert(std::abs(f_in.indoor_blend_weight - 1.0) < 1e-9);
    assert(std::hypot(f_in.map_pose.x_m - 8.50, f_in.map_pose.y_m - 1.50) < 1e-9);
    std::cout << "[PASS] Test E2: Indoor noisy 42m AMap strictly blocked from dragging MCL-PDR.\n";

    // 3. Single-frame GPS glitch near window MUST NOT flip Indoor -> Outdoor (hysteresis check)
    const GeoPoint outside_pt = fusion->indoorMapToGeo(-6.0, 1.5);
    AmapLocationSample glitch_gps{};
    glitch_gps.timestamp_ms = 2000;
    glitch_gps.lat_deg = outside_pt.lat_deg;
    glitch_gps.lon_deg = outside_pt.lon_deg;
    glitch_gps.accuracy_m = 6.0;
    glitch_gps.location_type = 1;  // GPS
    glitch_gps.valid = true;
    const auto f_glitch = fusion->update(indoor_loc, glitch_gps, map, nullptr);
    assert(f_glitch.env_mode == NavigationEnvironmentMode::Indoor);

    // 4. Indoor -> Entrance Portal -> Outdoor smooth transition & 50Hz PDR outdoor interpolation
    indoor_loc.pose.x_m = 1.40;
    indoor_loc.pose.y_m = 1.50;
    bool saw_transition = false;
    FusedNavigationPose f_out{};
    for (int i = 0; i < 4; ++i) {
        const GeoPoint g_step = fusion->indoorMapToGeo(-1.5 - 1.5 * i, 1.50);
        AmapLocationSample out_gps{};
        out_gps.timestamp_ms = 4000 + static_cast<uint64_t>(i) * 2000;
        out_gps.lat_deg = g_step.lat_deg;
        out_gps.lon_deg = g_step.lon_deg;
        out_gps.accuracy_m = 5.5;
        out_gps.location_type = 1;
        out_gps.valid = true;
        f_out = fusion->update(indoor_loc, out_gps, map, nullptr);
        if (f_out.env_mode == NavigationEnvironmentMode::Transition) {
            saw_transition = true;
            assert(f_out.indoor_blend_weight > 0.1 && f_out.indoor_blend_weight < 0.95);
        }
    }
    assert(saw_transition);
    assert(f_out.env_mode == NavigationEnvironmentMode::Outdoor);
    const double out_x_before_step = f_out.map_pose.x_m;

    // Between 2s AMap fixes, a PDR step smoothly moves outdoor pose forward!
    indoor_loc.step_detected = true;
    indoor_loc.pose.x_m += 0.65;
    const auto f_interp = fusion->update(indoor_loc, std::nullopt, map, nullptr);
    assert(f_interp.env_mode == NavigationEnvironmentMode::Outdoor);
    assert(std::abs((f_interp.map_pose.x_m - out_x_before_step) - 0.65) < 1e-6);
    std::cout << "[PASS] Test E3: Indoor -> Transition -> Outdoor hysteresis & inter-fix PDR smoothing verified.\n";

    // 5. Outdoor -> Entrance Portal -> Indoor automatic MCL-PDR re-seeding!
    auto indoor_engine = CreateLocalizationEngine(cfg);
    indoor_engine->resetAndCalibrate(12.0, 6.0, 1.57, 0.0);  // Stale old indoor pose far from door!

    bool saw_reenter_transition = false;
    bool reseeded = false;
    FusedNavigationPose f_reenter{};
    for (int i = 0; i < 4; ++i) {
        const GeoPoint g_in = fusion->indoorMapToGeo(0.5 + 0.5 * i, 1.50);
        AmapLocationSample in_fix{};
        in_fix.timestamp_ms = 14000 + static_cast<uint64_t>(i) * 2000;
        in_fix.lat_deg = g_in.lat_deg;
        in_fix.lon_deg = g_in.lon_deg;
        in_fix.accuracy_m = (i >= 1) ? 28.0 : 10.0;  // GPS degrades upon stepping under roof
        in_fix.location_type = (i >= 1) ? 5 : 1;
        in_fix.valid = true;
        indoor_loc.step_detected = false;
        f_reenter = fusion->update(indoor_loc, in_fix, map, indoor_engine.get());
        if (f_reenter.env_mode == NavigationEnvironmentMode::Transition) saw_reenter_transition = true;
        if (f_reenter.indoor_reseeded_from_amap) reseeded = true;
    }
    assert(saw_reenter_transition);
    assert(reseeded);
    assert(f_reenter.env_mode == NavigationEnvironmentMode::Indoor);
    assert(std::hypot(indoor_engine->currentPose().x_m - 1.50, indoor_engine->currentPose().y_m - 1.50) < 0.10);
    assert(map.isTraversable(indoor_engine->currentPose().x_m, indoor_engine->currentPose().y_m));
    std::cout << "[PASS] Test E4: Outdoor -> Entrance -> Indoor auto-reseed MCL-PDR verified (seeded=("
              << indoor_engine->currentPose().x_m << ", " << indoor_engine->currentPose().y_m << "), tts=\""
              << f_reenter.mode_hint_tts << "\").\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::string demo_yaml = "corridor_demo.yaml";
    if (argc >= 2) demo_yaml = argv[1];

    AlgorithmConfig cfg{};
    auto map = CreateGridMapEngine();
    assert(map->loadFromYaml(demo_yaml, cfg));

    TestAndroidClockwiseSignAlignment(*map);
    TestDualImuBenchmarks(*map);
    TestIndoorOutdoorAmapFusion(*map);

    std::cout << "\n[PathGuard] Dual-IMU + Indoor/Outdoor AMap Fusion Benchmark ALL PASSED!\n";
    return 0;
}
