/**
 * @file SafetyAStarPlanner.cpp
 * @brief 安全感知改进 8 邻域 A* 规划与动态避障重规划骨架实现 (成员 B 负责完善)
 */

#include <cmath>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class SafetyAStarPlanner final : public IPathPlanner {
public:
    explicit SafetyAStarPlanner(const AlgorithmConfig& cfg) : config_(cfg) {}

    NavPlanResult plan(const PoseEstimate& start_pose,
                       Point2M goal_pos,
                       const IGridMapEngine& /*map*/,
                       bool is_replan) override {
        // TODO(成员 B): 实现 Octile 启发 + 膨胀安全惩罚 8邻域 A* 及视线裁剪 (Line-of-Sight Pruning)
        NavPlanResult res{};
        res.success = true;
        res.is_replan = is_replan;
        res.compute_time_ms = 0.5;
        res.pruned_waypoints = {
            Point2M{start_pose.x_m, start_pose.y_m},
            goal_pos
        };
        const double dx = goal_pos.x_m - start_pose.x_m;
        const double dy = goal_pos.y_m - start_pose.y_m;
        res.total_length_m = std::hypot(dx, dy);
        res.initial_guidance.remain_dist_m = res.total_length_m;
        res.initial_guidance.should_speak_now = true;
        res.initial_guidance.is_urgent_tts = is_replan;
        res.initial_guidance.tts_text = is_replan
            ? "前方发现突发障碍物，已重新规划绕行路线"
            : "路径规划成功，请沿导盲杖引导前行";
        return res;
    }

    bool shouldReplan(const PoseEstimate& /*current_pose*/,
                      const std::vector<Point2M>& current_waypoints,
                      const IGridMapEngine& map) const override {
        for (size_t i = 0; i + 1 < current_waypoints.size(); ++i) {
            if (!map.isSegmentCollisionFree(current_waypoints[i], current_waypoints[i + 1], true)) {
                return true;
            }
        }
        return false;
    }

    GuidanceOutput computeGuidance(const PoseEstimate& current_pose,
                                   const std::vector<Point2M>& current_waypoints,
                                   double front_radar_horiz_dist_m) override {
        GuidanceOutput g{};
        if (current_waypoints.empty()) {
            return g;
        }
        const Point2M& goal = current_waypoints.back();
        g.remain_dist_m = std::hypot(goal.x_m - current_pose.x_m, goal.y_m - current_pose.y_m);
        if (g.remain_dist_m < 0.60) {
            g.arrived_at_goal = true;
            g.should_speak_now = true;
            g.is_urgent_tts = true;
            g.tts_text = "已到达目的地附近";
            return g;
        }
        if (front_radar_horiz_dist_m <= 0.50) {
            g.alert_level = AlertLevel::DangerStop;
            g.vibration_mode = VibrationMode::StopDanger;
            g.should_speak_now = true;
            g.is_urgent_tts = true;
            g.tts_text = "前方半米内有近距障碍，请立即停步";
        } else if (front_radar_horiz_dist_m <= 2.00) {
            g.alert_level = AlertLevel::Notice;
            g.vibration_mode = VibrationMode::PulseNotice;
        }
        return g;
    }

private:
    AlgorithmConfig config_;
};

std::unique_ptr<IPathPlanner> CreatePathPlanner(const AlgorithmConfig& cfg) {
    return std::make_unique<SafetyAStarPlanner>(cfg);
}

}  // namespace pathguard
