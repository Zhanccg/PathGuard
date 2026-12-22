#ifdef NDEBUG
#undef NDEBUG  // Keep the checks active in Release builds.
#endif
#include <cassert>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include "pathguard/core_interfaces.h"

namespace {

void checkAllSegmentsSafe(const pathguard::NavPlanResult& res,
                          const pathguard::IGridMapEngine& map) {
    assert(res.success);
    assert(!res.pruned_waypoints.empty());
    for (size_t i = 0; i + 1 < res.pruned_waypoints.size(); ++i) {
        assert(map.isSegmentCollisionFree(
            res.pruned_waypoints[i], res.pruned_waypoints[i + 1], true));
    }
}

void checkPlannerEdges() {
    using namespace pathguard;
    AlgorithmConfig cfg{};
    auto map = CreateGridMapEngine();
    auto planner = CreatePathPlanner(cfg);
    const auto yaml = std::filesystem::path(__FILE__).parent_path() / "obstacles.yaml";
    assert(map->loadFromYaml(yaml.string(), cfg));
    auto cell = [&](int c, int r) { return map->gridToWorld(c, r); };
    auto plan = [&](Point2M a, Point2M b, bool replan = false) {
        return planner->plan(PoseEstimate{a.x_m, a.y_m}, b, *map, replan);
    };

    // The diagonal touches the wall at (3,0). Only the two orthogonal steps are legal.
    const auto a = cell(2, 0), b = cell(3, 1);
    assert(!map->isSegmentCollisionFree(a, b));
    assert(!map->isSegmentCollisionFree(b, a, false));
    assert(!map->isSegmentCollisionFree({1.0, 0.125}, {1.0, 0.875}));
    assert(!map->isSegmentCollisionFree({1.0, 0.875}, {1.0, 0.125}, false));
    const auto corner = plan(a, b);
    checkAllSegmentsSafe(corner, *map);
    assert(std::abs(corner.total_length_m - 0.50) < 1e-9);

    // The straight line is legal but expensive. Keep the lower-cost detour.
    const auto detour = plan(cell(0, 1), cell(6, 1));
    checkAllSegmentsSafe(detour, *map);
    assert(detour.pruned_waypoints.size() > 2);
    assert(detour.total_length_m <= (2.0 + 4.0 * std::sqrt(2.0)) * 0.25 + 1e-9);
    const auto blocked = plan(cell(0, 1), cell(8, 1));
    assert(!blocked.success && blocked.pruned_waypoints.empty());
    assert(blocked.initial_guidance.alert_level == AlertLevel::DangerStop);
    assert(!plan(cell(7, 1), cell(8, 1)).success);
    assert(!plan(cell(0, 1), cell(3, 0)).success);
    assert(!plan(cell(-1, 1), cell(0, 1)).success);
    assert(!plan({std::numeric_limits<double>::quiet_NaN(), 0}, cell(0, 1)).success);

    const auto straight = plan(cell(0, 3), cell(6, 3), true);
    assert(straight.success && straight.pruned_waypoints.size() == 2);
    assert(std::abs(straight.total_length_m - 1.50) < 1e-9);
    assert(straight.initial_guidance.vibration_mode == VibrationMode::None);
    const auto reverse = plan(cell(6, 3), cell(0, 3), true);
    assert(reverse.success && reverse.initial_guidance.vibration_mode == VibrationMode::None);
    assert(reverse.initial_guidance.tts_text != straight.initial_guidance.tts_text);
    map->upsertTemporalObstacle(cell(3, 2).x_m, cell(3, 2).y_m, 1);
    assert(!map->isSegmentCollisionFree(cell(2, 2), cell(3, 3)));
    assert(map->isSegmentCollisionFree(cell(2, 2), cell(3, 3), false));
    const auto adjacent = cell(4, 2);
    map->upsertTemporalObstacle(adjacent.x_m, adjacent.y_m, 10);
    assert(!map->isTraversable(adjacent.x_m, adjacent.y_m));
    map->decayTemporalObstacles(2 + cfg.temporal_obs_ttl_ms);
    assert(map->isTraversable(cell(3, 2).x_m, cell(3, 2).y_m));
    assert(!map->isTraversable(adjacent.x_m, adjacent.y_m));

    const std::vector<Point2M> u_turn{{0, 0}, {0, 2}, {0.5, 2}, {0.5, 0}};
    const auto g = planner->computeGuidance({}, u_turn, 9.99);
    assert(!g.arrived_at_goal && std::abs(g.remain_dist_m - 4.5) < 1e-9);
    const auto turn = planner->computeGuidance({0, 2, kPi / 2}, u_turn, 9.99);
    assert(turn.vibration_mode == VibrationMode::AvoidRight && turn.should_speak_now);
    const auto stop = planner->computeGuidance({0.5, 0}, u_turn, 0.40);
    assert(!stop.arrived_at_goal && stop.alert_level == AlertLevel::DangerStop);
    assert(planner->computeGuidance({}, {}, 0.40).alert_level == AlertLevel::DangerStop);
    std::cout << "[PASS] Grid corners, penalties, blocked routes and guidance verified.\n";
}

void checkWaistMountAndDeepLearningGait(const pathguard::IGridMapEngine& map) {
    using namespace pathguard;

    // 1. Waist-mounted JY61P + horizontal radar (pitch=0 deg) MUST NOT be filtered by legacy 42 deg cane offset!
    AlgorithmConfig waist_cfg{};
    waist_cfg.radar_mount_mode = RadarMountMode::WaistHorizontal;
    waist_cfg.waist_radar_pitch_offset_deg = 0.0;
    waist_cfg.step_source = StepInputSource::DeepLearningGait;
    auto loc = CreateLocalizationEngine(waist_cfg);
    loc->resetAndCalibrate(1.50, 1.50, 0.0, 0.0);

    ImuSample waist_imu{};
    waist_imu.source = ImuSource::WaistExternalImu;
    waist_imu.timestamp_ms = 100;
    waist_imu.pitch_deg = 0.0;
    waist_imu.az_g = 2.5;  // Huge spike that WOULD trigger legacy peak detector if not bypassed!

    RadarSample obs_radar{100, 120, 1};
    GaitModelOutput gait_none{};
    gait_none.timestamp_ms = 100;
    gait_none.activity = GaitActivity::Walk;
    gait_none.step_event = false;
    gait_none.stream_valid = true;

    const auto r1 = loc->updateWithGait(waist_imu, obs_radar, gait_none, map);
    assert(r1.radar_validity == RadarValidity::ValidObstacle);
    assert(r1.detected_dynamic_obstacle.has_value());
    assert(std::abs(r1.radar_horiz_dist_m - 1.20) < 1e-6);
    assert(r1.pose.step_count == 0);  // Legacy peak bypassed -> zero double-counting!

    // 2. DL step_event=true with Walk (0.62m) advances position cleanly (default optimal MCL-PDR mode)
    GaitModelOutput gait_step{};
    gait_step.timestamp_ms = 600;
    gait_step.activity = GaitActivity::Walk;
    gait_step.step_event = true;
    gait_step.confidence = 0.96;
    gait_step.estimated_step_length_m = 0.62;
    gait_step.stream_valid = true;
    const auto r2 = loc->updateWithGait(waist_imu, RadarSample{600, 999, 0}, gait_step, map);
    assert(r2.step_detected);
    assert(r2.pose.step_count == 1);
    assert(std::abs(r2.pose.x_m - 2.12) < 0.05);
    assert(r2.pose.localization_confidence > 0.70);
    assert(r2.radar_validity == RadarValidity::ValidClear);
    const double x_after_step = r2.pose.x_m;

    // 3. DL step_event=true with Turn records pivot footstep WITHOUT advancing (x_m, y_m)!
    GaitModelOutput gait_turn{};
    gait_turn.timestamp_ms = 1200;
    gait_turn.activity = GaitActivity::Turn;
    gait_turn.step_event = true;
    gait_turn.estimated_step_length_m = 0.0;
    gait_turn.stream_valid = true;
    const auto r3 = loc->updateWithGait(waist_imu, RadarSample{1200, 999, 0}, gait_turn, map);
    assert(r3.step_detected);
    assert(r3.pose.step_count == 2);
    assert(std::abs(r3.pose.x_m - x_after_step) < 1e-6);  // Zero forward drift during in-place turn!

    // 4. Stream dropout/reboot (stream_valid=false) pauses nav and freezes position
    GaitModelOutput gait_drop{};
    gait_drop.timestamp_ms = 4200;
    gait_drop.activity = GaitActivity::Walk;
    gait_drop.step_event = true;
    gait_drop.estimated_step_length_m = 0.62;
    gait_drop.stream_valid = false;
    const auto r4 = loc->updateWithGait(waist_imu, RadarSample{4200, 999, 0}, gait_drop, map);
    assert(r4.nav_paused);
    assert(!r4.step_detected);
    assert(r4.pose.step_count == 2);
    assert(std::abs(r4.pose.x_m - x_after_step) < 1e-6);

    // 5. Cane pitch out-of-range explicitly sets InvalidPitchOutOfRange (NEVER ValidClear!)
    AlgorithmConfig cane_cfg{};
    cane_cfg.radar_mount_mode = RadarMountMode::CanePitchCompensated;
    cane_cfg.radar_mount_pitch_offset_deg = 42.0;
    auto cane_loc = CreateLocalizationEngine(cane_cfg);
    cane_loc->resetAndCalibrate(1.50, 1.50, 0.0, 0.0);
    ImuSample bad_cane_imu{};
    bad_cane_imu.source = ImuSource::CaneExternalImu;
    bad_cane_imu.pitch_deg = 0.0;  // |0 + 42| = 42 > 25 -> pitch out of range!
    const auto r5 = cane_loc->update(bad_cane_imu, RadarSample{100, 120, 1}, map);
    assert(r5.radar_validity == RadarValidity::InvalidPitchOutOfRange);
    assert(!r5.detected_dynamic_obstacle.has_value());

    std::cout << "[PASS] Waist-mount radar, InvalidPitchOutOfRange, and DL gait-driven PDR verified.\n";
}

}  // namespace

int main(int argc, char** argv) {
    using namespace pathguard;

    std::string demo_yaml = "corridor_demo.yaml";
    if (argc >= 2) {
        demo_yaml = argv[1];
    }

    AlgorithmConfig cfg{};
    auto map = CreateGridMapEngine();
    auto loc = CreateLocalizationEngine(cfg);
    auto planner = CreatePathPlanner(cfg);

    // 1. Load L-corridor demo map and test initial global A* plan + pruning.
    assert(map->loadFromYaml(demo_yaml, cfg));
    loc->resetAndCalibrate(1.50, 1.50, 0.0, 0.0);

    PoseEstimate start_pose = loc->currentPose();
    NavPlanResult global_res = planner->plan(start_pose, Point2M{13.50, 6.50}, *map, /*is_replan=*/false);
    checkAllSegmentsSafe(global_res, *map);
    assert(global_res.pruned_waypoints.front().x_m == start_pose.x_m);
    assert(global_res.pruned_waypoints.front().y_m == start_pose.y_m);
    assert(global_res.pruned_waypoints.back().x_m == 13.50);
    assert(global_res.pruned_waypoints.back().y_m == 6.50);
    assert(global_res.pruned_waypoints.size() >= 2);
    assert(global_res.pruned_waypoints.size() < 20);  // line-of-sight pruning removed grid stair-steps
    assert(global_res.total_length_m > 10.0);
    assert(global_res.initial_guidance.alert_level == AlertLevel::Safe);
    assert(!global_res.initial_guidance.tts_text.empty());
    std::cout << "[PASS] Global L-corridor A*: waypoints=" << global_res.pruned_waypoints.size()
              << " len=" << global_res.total_length_m << "m"
              << " time=" << global_res.compute_time_ms << "ms\n";

    // Path must be clear right after global planning.
    assert(!planner->shouldReplan(start_pose, global_res.pruned_waypoints, *map));

    // 2. Radar detects sudden dynamic obstacle ahead at 1.3m -> insert temporal obstacle -> replan!
    ImuSample imu{};
    RadarSample radar{20, 130, 1};
    LocalizationOutput out = loc->update(imu, radar, *map);
    assert(out.detected_dynamic_obstacle.has_value());
    map->upsertTemporalObstacle(
        out.detected_dynamic_obstacle->x_m,
        out.detected_dynamic_obstacle->y_m,
        /*now_ms=*/20);
    assert(planner->shouldReplan(out.pose, global_res.pruned_waypoints, *map));

    NavPlanResult replan_res = planner->plan(out.pose, Point2M{13.50, 6.50}, *map, /*is_replan=*/true);
    checkAllSegmentsSafe(replan_res, *map);
    assert(replan_res.is_replan);
    assert(!planner->shouldReplan(out.pose, replan_res.pruned_waypoints, *map));
    assert(replan_res.initial_guidance.alert_level == AlertLevel::ReplanAvoid);
    assert(replan_res.initial_guidance.is_urgent_tts);
    assert(replan_res.initial_guidance.vibration_mode == VibrationMode::AvoidLeft ||
           replan_res.initial_guidance.vibration_mode == VibrationMode::AvoidRight);
    std::cout << "[PASS] Dynamic replan around radar obstacle: waypoints="
              << replan_res.pruned_waypoints.size()
              << " len=" << replan_res.total_length_m << "m"
              << " time=" << replan_res.compute_time_ms << "ms"
              << " tts=\"" << replan_res.initial_guidance.tts_text << "\"\n";

    // 3. Temporal obstacle decays after TTL -> clear obstacle & verify direct path works again.
    map->decayTemporalObstacles(20 + cfg.temporal_obs_ttl_ms + 100);
    assert(map->activeTemporalObstacles().empty());
    assert(!planner->shouldReplan(start_pose, global_res.pruned_waypoints, *map));
    // A (4,1) offset is 0.206 m at 5 cm/cell, inside the 0.22 m core.
    const auto obs = map->worldToGrid(4.0, 1.5);
    const auto near = map->gridToWorld(obs.col + 4, obs.row + 1);
    const auto far = map->gridToWorld(obs.col + 4, obs.row + 2);
    const auto other = map->gridToWorld(obs.col + 9, obs.row);
    map->upsertTemporalObstacle(4.0, 1.5, 100);
    assert(!map->isTraversable(near.x_m, near.y_m));
    assert(map->isTraversable(far.x_m, far.y_m));
    const auto snapped = map->snapToNearestSafePoint(near);
    assert(std::abs(std::hypot(near.x_m - snapped.x_m, near.y_m - snapped.y_m) - 0.05) < 1e-9);
    assert(!planner->plan({near.x_m, near.y_m}, {8.50, 1.50}, *map).success);
    map->upsertTemporalObstacle(other.x_m, other.y_m, 500);
    map->decayTemporalObstacles(101 + cfg.temporal_obs_ttl_ms);
    assert(map->isTraversable(near.x_m, near.y_m));
    assert(!map->isTraversable(other.x_m, other.y_m));
    assert(map->traversalPenaltyCost(obs.col + 4, obs.row + 1) > 0);
    map->clearTemporalObstacles();
    assert(map->traversalPenaltyCost(obs.col + 4, obs.row + 1) == 0);
    assert(!map->isTraversable(0, 0));
    std::cout << "[PASS] Temporal obstacle TTL decay verified.\n";

    // 4. Start == goal edge case & guidance thresholds.
    NavPlanResult same_res = planner->plan(start_pose, Point2M{1.50, 1.50}, *map, false);
    assert(same_res.success);
    assert(same_res.initial_guidance.arrived_at_goal);
    GuidanceOutput g_stop = planner->computeGuidance(start_pose, global_res.pruned_waypoints, 0.40);
    assert(g_stop.alert_level == AlertLevel::DangerStop);
    assert(g_stop.vibration_mode == VibrationMode::StopDanger);
    GuidanceOutput g_notice = planner->computeGuidance(start_pose, global_res.pruned_waypoints, 1.50);
    assert(g_notice.alert_level == AlertLevel::Notice);
    assert(g_notice.vibration_mode == VibrationMode::PulseNotice);
    std::cout << "[PASS] Edge cases & guidance thresholds verified.\n";

    // 5. Off-route deviation triggers shouldReplan().
    PoseEstimate drifted = start_pose;
    drifted.y_m += 1.60;
    assert(planner->shouldReplan(drifted, global_res.pruned_waypoints, *map));
    std::cout << "[PASS] Off-route deviation replan trigger verified.\n";

    checkPlannerEdges();
    checkWaistMountAndDeepLearningGait(*map);

    // 6. Exercise the full span of the optional room map, even if its center is unknown.
    if (argc >= 3) {
        auto real_map = CreateGridMapEngine();
        assert(real_map->loadFromYaml(argv[2], cfg));
        const MapMetaInfo m = real_map->metaInfo();
        Point2M first{}, last{};
        int count = 0;
        for (int r = 0; r < m.height_px; ++r) {
            for (int c = 0; c < m.width_px; ++c) {
                const auto p = real_map->gridToWorld(c, r);
                if (!real_map->isTraversable(p.x_m, p.y_m)) continue;
                if (count++ == 0) first = p;
                last = p;
            }
        }
        assert(count >= 2);
        const auto rr = planner->plan({first.x_m, first.y_m}, last, *real_map);
        checkAllSegmentsSafe(rr, *real_map);
        std::cout << "[PASS] Room map A*: waypoints=" << rr.pruned_waypoints.size()
                  << " len=" << rr.total_length_m << "m time=" << rr.compute_time_ms << "ms\n";
    }

    std::cout << "[PathGuard] Member 1 core_algo_cpp tests ALL PASSED!\n";
    return 0;
}
