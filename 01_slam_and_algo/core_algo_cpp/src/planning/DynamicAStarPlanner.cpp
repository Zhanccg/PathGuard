#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <queue>
#include <vector>
#include "pathguard/core_interfaces.h"
#include "../map/GridSegment.h"

namespace pathguard {

namespace {

constexpr double kSqrt2 = 1.41421356237309504880;
using detail::kBlockedPenalty;
constexpr double kInfCost = 1e18;
constexpr double kArrivalRadiusM = 0.60;

struct HeapNode {
    double f{0.0};
    double h{0.0};
    int id{0};
    bool operator>(const HeapNode& o) const { return f == o.f ? h > o.h : f > o.f; }
};

inline double octileDistance(int c1, int r1, int c2, int r2) {
    const int dx = std::abs(c1 - c2);
    const int dy = std::abs(r1 - r2);
    return static_cast<double>(dx + dy) + (kSqrt2 - 2.0) * static_cast<double>(std::min(dx, dy));
}

inline double distance(Point2M a, Point2M b) {
    return std::hypot(b.x_m - a.x_m, b.y_m - a.y_m);
}

inline double pointToSegmentDistSq(Point2M p, Point2M a, Point2M b, Point2M& closest) {
    const double abx = b.x_m - a.x_m;
    const double aby = b.y_m - a.y_m;
    const double len2 = abx * abx + aby * aby;
    double t = 0.0;
    if (len2 > 1e-12) {
        t = ((p.x_m - a.x_m) * abx + (p.y_m - a.y_m) * aby) / len2;
        t = std::max(0.0, std::min(1.0, t));
    }
    closest.x_m = a.x_m + t * abx;
    closest.y_m = a.y_m + t * aby;
    const double dx = p.x_m - closest.x_m;
    const double dy = p.y_m - closest.y_m;
    return dx * dx + dy * dy;
}

inline size_t findClosestSegmentIndex(Point2M pos, const std::vector<Point2M>& wps) {
    size_t best_idx = 0;
    double best_d2 = kInfCost;
    Point2M closest{};
    for (size_t i = 0; i + 1 < wps.size(); ++i) {
        const double d2 = pointToSegmentDistSq(pos, wps[i], wps[i + 1], closest);
        // At a shared waypoint prefer the outgoing segment.
        if (d2 < best_d2 || d2 == 0.0) {
            best_d2 = d2;
            best_idx = i;
        }
    }
    return best_idx;
}

}  // namespace

class DynamicAStarPlanner final : public IPathPlanner {
public:
    explicit DynamicAStarPlanner(const AlgorithmConfig& cfg) : config_(cfg) {}

    NavPlanResult plan(const PoseEstimate& start_pose,
                       Point2M goal_pos,
                       const IGridMapEngine& map,
                       bool is_replan) override {
        const auto t0 = std::chrono::steady_clock::now();
        NavPlanResult res{};
        res.is_replan = is_replan;

        const MapMetaInfo meta = map.metaInfo();
        const int W = meta.width_px;
        const int H = meta.height_px;
        if (W <= 0 || H <= 0 || meta.resolution_m <= 0.0 ||
            !std::isfinite(start_pose.walk_yaw_rad)) {
            fillBlockedGuidance(res);
            res.compute_time_ms = elapsedMs(t0);
            return res;
        }
        const size_t N = static_cast<size_t>(W) * static_cast<size_t>(H);

        const Point2M start_pos{start_pose.x_m, start_pose.y_m};
        // Never move the user's pose to the far side of an obstacle.
        const Point2M safe_goal = map.snapToNearestSafePoint(goal_pos);

        if (!map.isTraversable(start_pos.x_m, start_pos.y_m) ||
            !map.isTraversable(safe_goal.x_m, safe_goal.y_m) ||
            distance(safe_goal, goal_pos) >= kArrivalRadiusM) {
            fillBlockedGuidance(res);
            res.compute_time_ms = elapsedMs(t0);
            return res;
        }

        const GridIndex start_g = map.worldToGrid(start_pos.x_m, start_pos.y_m);
        const GridIndex goal_g = map.worldToGrid(safe_goal.x_m, safe_goal.y_m);
        if (start_g.col < 0 || start_g.col >= W || start_g.row < 0 || start_g.row >= H ||
            goal_g.col < 0 || goal_g.col >= W || goal_g.row < 0 || goal_g.row >= H) {
            fillBlockedGuidance(res);
            res.compute_time_ms = elapsedMs(t0);
            return res;
        }

        // Row-major linear grid index: row * W + col.
        const int start_id = start_g.row * W + start_g.col;
        const int goal_id = goal_g.row * W + goal_g.col;

        const double straight_length = distance(start_pos, safe_goal);
        const double direct = detail::segmentCost(map, start_pos, safe_goal);
        if (start_id == goal_id && !std::isfinite(direct)) {
            fillBlockedGuidance(res);
            res.compute_time_ms = elapsedMs(t0);
            return res;
        }
        if (start_id == goal_id && straight_length < kArrivalRadiusM) {
            res.success = true;
            res.pruned_waypoints.push_back(safe_goal);
            res.total_length_m = 0.0;
            res.initial_guidance.arrived_at_goal = true;
            res.initial_guidance.should_speak_now = true;
            res.initial_guidance.is_urgent_tts = true;
            res.initial_guidance.tts_text = "已到达目的地附近";
            res.compute_time_ms = elapsedMs(t0);
            return res;
        }

        // No path can beat a straight line with zero penalty.
        if (start_id == goal_id || direct <= straight_length + 1e-9) {
            res.pruned_waypoints = {start_pos, safe_goal};
            finishPlan(res, start_pose);
            res.compute_time_ms = elapsedMs(t0);
            return res;
        }

        // ==================== 1. 8-connected A* with inflation penalty & anti-corner-cutting ====================
        std::vector<double> g_score(N, kInfCost);
        std::vector<int> parent(N, -1);
        std::vector<uint8_t> closed(N, 0);

        std::priority_queue<HeapNode, std::vector<HeapNode>, std::greater<HeapNode>> pq;
        g_score[static_cast<size_t>(start_id)] = 0.0;
        const double start_h = straight_length / meta.resolution_m;
        const auto goal_center = map.gridToWorld(goal_g.col, goal_g.row);
        const double goal_offset = distance(goal_center, safe_goal) / meta.resolution_m;
        pq.push(HeapNode{start_h, start_h, start_id});

        bool found = false;
        while (!pq.empty()) {
            const HeapNode cur = pq.top();
            pq.pop();
            const size_t cid = static_cast<size_t>(cur.id);
            if (closed[cid]) {
                continue;
            }
            closed[cid] = 1;

            if (cur.id == goal_id) {
                found = true;
                break;
            }

            const int col = cur.id % W;
            const int row = cur.id / W;
            const double cur_pen = map.traversalPenaltyCost(col, row);

            for (int dr = -1; dr <= 1; ++dr) {
                for (int dc = -1; dc <= 1; ++dc) {
                    if (dr == 0 && dc == 0) {
                        continue;
                    }
                    const int nc = col + dc;
                    const int nr = row + dr;
                    if (nc < 0 || nc >= W || nr < 0 || nr >= H) {
                        continue;
                    }
                    const int nid_i = nr * W + nc;
                    const size_t nid = static_cast<size_t>(nid_i);
                    if (closed[nid]) {
                        continue;
                    }

                    const bool diagonal = dc != 0 && dr != 0;
                    const double pen = map.traversalPenaltyCost(nc, nr);
                    if (pen >= kBlockedPenalty) continue;

                    // A center-to-center edge spends half its length in each cell.
                    double edge = (diagonal ? kSqrt2 : 1.0) * (1.0 + 0.5 * (cur_pen + pen));
                    if (cur.id == start_id || nid_i == goal_id) {
                        const auto a = cur.id == start_id ? start_pos : map.gridToWorld(col, row);
                        const auto b = nid_i == goal_id ? safe_goal : map.gridToWorld(nc, nr);
                        edge = detail::segmentCost(map, a, b) / meta.resolution_m;
                    }
                    const double g_new = g_score[cid] + edge;
                    if (g_new >= g_score[nid]) continue;
                    // Check the two sides only for a diagonal that could improve the path.
                    if (diagonal && (map.traversalPenaltyCost(nc, row) >= kBlockedPenalty ||
                                     map.traversalPenaltyCost(col, nr) >= kBlockedPenalty)) {
                        continue;
                    }
                    g_score[nid] = g_new;
                    parent[nid] = cur.id;
                    // An off-center goal can shorten the last step by at most goal_offset.
                    const double h = std::max(0.0, octileDistance(nc, nr, goal_g.col, goal_g.row) - goal_offset);
                    pq.push(HeapNode{g_new + h, h, nid_i});
                }
            }
        }

        if (!found) {
            fillBlockedGuidance(res);
            res.compute_time_ms = elapsedMs(t0);
            return res;
        }

        std::vector<Point2M> dense_path;
        std::vector<double> prefix_cost;
        for (int id = goal_id; id != -1; id = parent[static_cast<size_t>(id)]) {
            dense_path.push_back(map.gridToWorld(id % W, id / W));
            prefix_cost.push_back(g_score[id] * meta.resolution_m);
            if (id == start_id) {
                break;
            }
        }
        std::reverse(dense_path.begin(), dense_path.end());
        std::reverse(prefix_cost.begin(), prefix_cost.end());

        dense_path.front() = start_pos;
        dense_path.back() = safe_goal;

        res.pruned_waypoints.push_back(dense_path.front());
        size_t anchor = 0;
        while (anchor + 1 < dense_path.size()) {
            size_t next_idx = anchor + 1;
            for (size_t j = dense_path.size() - 1; j > anchor + 1; --j) {
                // Reject shortcuts that undo the clearance bought by A*.
                const double cost = detail::segmentCost(map, dense_path[anchor], dense_path[j]);
                if (cost <= prefix_cost[j] - prefix_cost[anchor] + 1e-9) {
                    next_idx = j;
                    break;
                }
            }
            res.pruned_waypoints.push_back(dense_path[next_idx]);
            anchor = next_idx;
        }

        finishPlan(res, start_pose);
        res.compute_time_ms = elapsedMs(t0);
        return res;
    }

    bool shouldReplan(const PoseEstimate& current_pose,
                      const std::vector<Point2M>& current_waypoints,
                      const IGridMapEngine& map) const override {
        if (current_waypoints.size() < 2) {
            return false;
        }
        const Point2M cur{current_pose.x_m, current_pose.y_m};
        const size_t seg_idx = findClosestSegmentIndex(cur, current_waypoints);

        // If the user has deviated significantly from the closest path segment, trigger replan.
        Point2M closest{};
        const double dev_d2 = pointToSegmentDistSq(
            cur, current_waypoints[seg_idx], current_waypoints[seg_idx + 1], closest);
        if (dev_d2 > 1.2 * 1.2) {
            return true;
        }

        // Check only remaining segments from current closest segment onward so already-passed
        // segments do not cause spurious replanning loops.
        if (!map.isSegmentCollisionFree(cur, current_waypoints[seg_idx + 1], /*check_temporal_obs=*/true)) {
            return true;
        }
        for (size_t i = seg_idx + 1; i + 1 < current_waypoints.size(); ++i) {
            if (!map.isSegmentCollisionFree(current_waypoints[i], current_waypoints[i + 1], /*check_temporal_obs=*/true)) {
                return true;
            }
        }
        return false;
    }

    GuidanceOutput computeGuidance(const PoseEstimate& current_pose,
                                   const std::vector<Point2M>& current_waypoints,
                                   double front_radar_horiz_dist_m) override {
        GuidanceOutput g{};
        const Point2M cur{current_pose.x_m, current_pose.y_m};
        size_t next = current_waypoints.size() < 2 ? 0 :
                      findClosestSegmentIndex(cur, current_waypoints) + 1;
        // Connectors around a snapped grid cell can contribute several nearby points.
        // The caller checks visibility before instructing the user toward this target.
        while (next + 1 < current_waypoints.size() && distance(cur, current_waypoints[next]) <= 0.30) {
            ++next;
        }
        Point2M prev = cur;
        for (size_t i = next; i < current_waypoints.size(); ++i) {
            const auto& p = current_waypoints[i];
            g.remain_dist_m += distance(prev, p);
            prev = p;
        }
        if (front_radar_horiz_dist_m <= 0.50 || current_waypoints.empty() ||
            !std::isfinite(g.remain_dist_m) || !std::isfinite(current_pose.walk_yaw_rad)) {
            g.alert_level = AlertLevel::DangerStop;
            g.vibration_mode = VibrationMode::StopDanger;
            g.should_speak_now = true;
            g.is_urgent_tts = true;
            g.tts_text = front_radar_horiz_dist_m <= 0.50 ?
                "前方半米内有近距障碍，请立即停步" : "暂无可用路线，请原地停步";
            return g;
        }
        if (g.remain_dist_m < kArrivalRadiusM) {
            g.arrived_at_goal = true;
            g.should_speak_now = true;
            g.is_urgent_tts = true;
            g.tts_text = "已到达目的地附近";
            return g;
        }
        if (front_radar_horiz_dist_m <= 2.00) {
            g.alert_level = AlertLevel::Notice;
            g.vibration_mode = VibrationMode::PulseNotice;
            return g;
        }

        // Gentle turn hint when next waypoint deviates substantially from heading.
        if (current_waypoints.size() >= 2) {
            const Point2M& target = current_waypoints[next];
            const double dx = target.x_m - cur.x_m;
            const double dy = target.y_m - cur.y_m;
            const double leg_dist = std::hypot(dx, dy);
            if (leg_dist > 0.30) {
                const double target_yaw = std::atan2(dy, dx);
                const double yaw_err = WrapToPi(target_yaw - current_pose.walk_yaw_rad);
                g.next_waypoint_index = next;
                g.next_waypoint_dist_m = leg_dist;
                g.next_heading_error_rad = yaw_err;
                if (std::abs(yaw_err) > DegToRad(35.0)) {
                    g.alert_level = AlertLevel::Notice;
                    g.should_speak_now = true;
                    if (std::abs(yaw_err) >= DegToRad(165.0)) {
                        g.tts_text = "路线在身后，请停步确认方向";
                    } else if (yaw_err > 0.0) {
                        g.vibration_mode = VibrationMode::AvoidLeft;
                        g.tts_text = "前方请向左转";
                    } else {
                        g.vibration_mode = VibrationMode::AvoidRight;
                        g.tts_text = "前方请向右转";
                    }
                }
            }
        }
        return g;
    }

private:
    static void finishPlan(NavPlanResult& res, const PoseEstimate& start_pose) {
        double total_len = 0.0;
        for (size_t i = 0; i + 1 < res.pruned_waypoints.size(); ++i) {
            total_len += distance(res.pruned_waypoints[i], res.pruned_waypoints[i + 1]);
        }
        res.total_length_m = total_len;
        res.success = true;

        res.initial_guidance.remain_dist_m = res.total_length_m;
        res.initial_guidance.should_speak_now = true;

        if (res.is_replan && res.pruned_waypoints.size() >= 2) {
            const double dx = res.pruned_waypoints[1].x_m - res.pruned_waypoints[0].x_m;
            const double dy = res.pruned_waypoints[1].y_m - res.pruned_waypoints[0].y_m;
            const double yaw_err = WrapToPi(std::atan2(dy, dx) - start_pose.walk_yaw_rad);

            res.initial_guidance.alert_level = AlertLevel::ReplanAvoid;
            res.initial_guidance.is_urgent_tts = true;
            if (std::abs(yaw_err) <= DegToRad(15.0)) {
                res.initial_guidance.tts_text = "路线已更新，请留意前方路况";
            } else if (std::abs(yaw_err) >= DegToRad(165.0)) {
                res.initial_guidance.tts_text = "新路线在身后，请停步确认方向";
            } else if (yaw_err > 0.0) {
                res.initial_guidance.vibration_mode = VibrationMode::AvoidLeft;
                res.initial_guidance.tts_text = "前方发现突发障碍物，请向左前方绕行";
            } else {
                res.initial_guidance.vibration_mode = VibrationMode::AvoidRight;
                res.initial_guidance.tts_text = "前方发现突发障碍物，请向右前方绕行";
            }
        } else {
            res.initial_guidance.alert_level = AlertLevel::Safe;
            res.initial_guidance.vibration_mode = VibrationMode::None;
            res.initial_guidance.is_urgent_tts = false;
            res.initial_guidance.tts_text = "路径规划成功，请沿引导前行";
        }
    }

    static double elapsedMs(std::chrono::steady_clock::time_point t0) {
        const auto t1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(t1 - t0).count();
    }

    static void fillBlockedGuidance(NavPlanResult& res) {
        res.success = false;
        res.total_length_m = 0.0;
        res.initial_guidance.alert_level = AlertLevel::DangerStop;
        res.initial_guidance.vibration_mode = VibrationMode::StopDanger;
        res.initial_guidance.should_speak_now = true;
        res.initial_guidance.is_urgent_tts = true;
        res.initial_guidance.tts_text = "前方通道受阻，请原地停步";
    }

    AlgorithmConfig config_;
};

std::unique_ptr<IPathPlanner> CreatePathPlanner(const AlgorithmConfig& cfg) {
    return std::make_unique<DynamicAStarPlanner>(cfg);
}

}  // namespace pathguard
