#include <cmath>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class DynamicAStarPlanner final : public IPathPlanner {
public:
    explicit DynamicAStarPlanner(const AlgorithmConfig& cfg) : config_(cfg) {}

    NavPlanResult plan(const PoseEstimate& start_pose,
                       Point2M goal_pos,
                       const IGridMapEngine& /*map*/,
                       bool is_replan) override {
        // TODO(成员 1): 实现 8邻域安全代价改进 A* + 视线简化 + 左右绕行判别词生成
        NavPlanResult res{};
        res.success = true;
        res.is_replan = is_replan;
        res.compute_time_ms = 0.5;
        res.pruned_waypoints = {Point2M{start_pose.x_m, start_pose.y_m}, goal_pos};
        res.total_length_m = std::hypot(goal_pos.x_m - start_pose.x_m, goal_pos.y_m - start_pose.y_m);
        res.initial_guidance.remain_dist_m = res.total_length_m;
        res.initial_guidance.should_speak_now = true;
        res.initial_guidance.is_urgent_tts = is_replan;
        res.initial_guidance.alert_level = is_replan ? AlertLevel::ReplanAvoid : AlertLevel::Safe;
        res.initial_guidance.vibration_mode = is_replan ? VibrationMode::AvoidRight : VibrationMode::None;
        res.initial_guidance.tts_text = is_replan
            ? "前方发现突发障碍物，请向右绕行"
            : "路径规划完成，请沿引导前行";
        return res;
    }

    bool shouldReplan(const PoseEstimate&,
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
        if (current_waypoints.empty()) return g;
        const Point2M& goal = current_waypoints.back();
        g.remain_dist_m = std::hypot(goal.x_m - current_pose.x_m, goal.y_m - current_pose.y_m);
        if (g.remain_dist_m < 0.60) {
            g.arrived_at_goal = true;
            g.should_speak_now = true;
            g.is_urgent_tts = true;
            g.tts_text = "已到达目的地";
            return g;
        }
        if (front_radar_horiz_dist_m <= 0.50) {
            g.alert_level = AlertLevel::DangerStop;
            g.vibration_mode = VibrationMode::StopDanger;
            g.should_speak_now = true;
            g.is_urgent_tts = true;
            g.tts_text = "前方半米有近距障碍，请立即停步";
        }
        return g;
    }

private:
    AlgorithmConfig config_;
};

std::unique_ptr<IPathPlanner> CreatePathPlanner(const AlgorithmConfig& cfg) {
    return std::make_unique<DynamicAStarPlanner>(cfg);
}

}  // namespace pathguard