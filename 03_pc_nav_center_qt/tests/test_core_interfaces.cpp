/**
 * @file test_core_interfaces.cpp
 * @brief 契约接口联调冒烟测试 (成员 B 扩充算法单测用例)
 */

#include <cassert>
#include <cmath>
#include <iostream>
#include "pathguard/core_interfaces.h"

int main() {
    using namespace pathguard;

    AlgorithmConfig cfg{};
    auto map = CreateGridMapEngine();
    auto loc = CreateLocalizationEngine(cfg);
    auto planner = CreatePathPlanner(cfg);

    assert(map->loadFromYaml("corridor_demo.yaml", cfg));

    // 验证世界坐标 <-> 栅格坐标双向换算一致性
    const GridIndex g = map->worldToGrid(1.52, 1.52);
    const Point2M w = map->gridToWorld(g.col, g.row);
    assert(std::abs(w.x_m - 1.525) < 1e-6);
    assert(std::abs(w.y_m - 1.525) < 1e-6);

    // 验证定位初始化与突发障碍检出流水线
    loc->resetAndCalibrate(1.50, 1.50, 0.0, 10.0);
    CaneImuRadarSample sample{};
    sample.seq = 1;
    sample.timestamp_ms = 20;
    sample.yaw_deg = 10.0;
    sample.pitch_deg = -42.0;
    sample.radar_dist_cm = 120;
    sample.radar_state = 1;

    const LocalizationOutput out = loc->update(sample, *map);
    assert(out.detected_dynamic_obstacle.has_value());

    const NavPlanResult plan_res = planner->plan(out.pose, Point2M{13.5, 6.5}, *map, false);
    assert(plan_res.success);

    std::cout << "[PathGuard] All core interface contract smoke tests passed!\n";
    return 0;
}
