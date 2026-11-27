#include <cassert>
#include <iostream>
#include "pathguard/core_interfaces.h"

int main() {
    using namespace pathguard;
    AlgorithmConfig cfg{};
    auto map = CreateGridMapEngine();
    auto loc = CreateLocalizationEngine(cfg);
    auto planner = CreatePathPlanner(cfg);

    assert(map->loadFromYaml("corridor_demo.yaml", cfg));
    loc->resetAndCalibrate(1.50, 1.50, 0.0, 0.0);

    ImuSample imu{};
    RadarSample radar{20, 130, 1};
    auto out = loc->update(imu, radar, *map);
    assert(out.detected_dynamic_obstacle.has_value());

    auto res = planner->plan(out.pose, Point2M{13.5, 6.5}, *map, true);
    assert(res.success);
    std::cout << "[PathGuard] Member 1 core_algo_cpp smoke test passed!\n";
    return 0;
}