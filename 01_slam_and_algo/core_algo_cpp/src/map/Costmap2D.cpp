#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <vector>
#include "pathguard/core_interfaces.h"
#include "GridSegment.h"

namespace pathguard {

struct TempObsRecord {
    int col{0};
    int row{0};
    double x_m{0.0};
    double y_m{0.0};
    double horiz_dist_m{1.0};
    uint64_t last_seen_ms{0};
};

class Costmap2D final : public IGridMapEngine {
public:
    bool loadFromYaml(const std::string& yaml_file_path, const AlgorithmConfig& config) override {
        config_ = config;
        std::ifstream yfin(yaml_file_path);
        if (!yfin.is_open()) return false;

        std::string pgm_name;
        std::string line;
        while (std::getline(yfin, line)) {
            if (line.find("image:") == 0) {
                pgm_name = line.substr(6);
                pgm_name.erase(0, pgm_name.find_first_not_of(" \t\r\n"));
                pgm_name.erase(pgm_name.find_last_not_of(" \t\r\n") + 1);
            } else if (line.find("resolution:") == 0) {
                meta_.resolution_m = std::stod(line.substr(11));
            } else if (line.find("origin:") == 0) {
                auto lb = line.find('['), rb = line.find(']');
                if (lb != std::string::npos && rb != std::string::npos) {
                    std::string inside = line.substr(lb + 1, rb - lb - 1);
                    std::replace(inside.begin(), inside.end(), ',', ' ');
                    std::istringstream iss(inside);
                    iss >> meta_.origin_x_m >> meta_.origin_y_m;
                }
            }
        }

        if (pgm_name.empty() || meta_.resolution_m <= 0.0) return false;
        namespace fs = std::filesystem;
        fs::path pgm_path = fs::path(yaml_file_path).parent_path() / pgm_name;
        std::ifstream pfin(pgm_path, std::ios::binary);  // Windows 读二进制 P5 必须带 binary！
        if (!pfin.is_open()) return false;

        std::string magic;
        int max_val = 255;
        pfin >> magic;
        auto skipComments = [&pfin]() {
            pfin >> std::ws;
            while (pfin.peek() == '#') {
                std::string dummy;
                std::getline(pfin, dummy);
                pfin >> std::ws;
            }
        };
        skipComments(); pfin >> meta_.width_px;
        skipComments(); pfin >> meta_.height_px;
        skipComments(); pfin >> max_val;
        pfin.get();  //max_val 后面的单个换行/空格

        if (meta_.width_px <= 0 || meta_.height_px <= 0 || max_val <= 0) return false;
        const size_t total = static_cast<size_t>(meta_.width_px) * static_cast<size_t>(meta_.height_px);
        static_pixels_.resize(total);
        if (magic == "P5") {
            pfin.read(reinterpret_cast<char*>(static_pixels_.data()), static_cast<std::streamsize>(total));
            if (pfin.gcount() != static_cast<std::streamsize>(total)) return false;
        } else if (magic == "P2") {
            for (size_t i = 0; i < total; ++i) {
                int v = 0; pfin >> v;
                static_pixels_[i] = static_cast<uint8_t>(v);
            }
        } else {
            return false;
        }

        temporal_obs_.clear();
        buildStaticInflation();
        return true;
    }

    MapMetaInfo metaInfo() const override { return meta_; }

    GridIndex worldToGrid(double x_m, double y_m) const override {
        const double col = std::floor((x_m - meta_.origin_x_m) / meta_.resolution_m);
        const double row = meta_.height_px - 1 - std::floor((y_m - meta_.origin_y_m) / meta_.resolution_m);
        constexpr auto low = std::numeric_limits<int>::min();
        constexpr auto high = std::numeric_limits<int>::max();
        if (!(col >= low && col <= high && row >= low && row <= high)) {
            return GridIndex{-1, -1};
        }
        return GridIndex{static_cast<int>(col), static_cast<int>(row)};
    }

    Point2M gridToWorld(int col, int row) const override {
        return Point2M{
            meta_.origin_x_m + (col + 0.5) * meta_.resolution_m,
            meta_.origin_y_m + (meta_.height_px - 1 - row + 0.5) * meta_.resolution_m
        };
    }

    bool isTraversable(double x_m, double y_m) const override {
        const GridIndex g = worldToGrid(x_m, y_m);
        return traversalPenaltyCost(g.col, g.row) < detail::kBlockedPenalty;
    }

    double traversalPenaltyCost(int col, int row) const override {
        if (col < 0 || col >= meta_.width_px || row < 0 || row >= meta_.height_px ||
            penalties_.empty()) {
            return 1e9;
        }
        return penalties_[static_cast<size_t>(row) * meta_.width_px + col];
    }

    bool isSegmentCollisionFree(Point2M from, Point2M to, bool check_temporal_obs) const override {
        return std::isfinite(detail::segmentCost(*this, from, to, check_temporal_obs));
    }

    double raycastStaticWallDist(Point2M origin, double angle_rad, double max_range_m) const override {
        const double step = meta_.resolution_m * 0.5;
        for (double dist = step; dist <= max_range_m; dist += step) {
            const double px = origin.x_m + dist * std::cos(angle_rad);
            const double py = origin.y_m + dist * std::sin(angle_rad);
            const GridIndex g = worldToGrid(px, py);
            if (g.col < 0 || g.col >= meta_.width_px || g.row < 0 || g.row >= meta_.height_px) return dist;
            if (static_pixels_[static_cast<size_t>(g.row * meta_.width_px + g.col)] <= 50) return dist;
        }
        return max_range_m;
    }

    Point2M snapToNearestSafePoint(Point2M raw_pos) const override {
        if (isTraversable(raw_pos.x_m, raw_pos.y_m)) return raw_pos;
        const GridIndex g0 = worldToGrid(raw_pos.x_m, raw_pos.y_m);
        if (!isSegmentCollisionFree(raw_pos, raw_pos, false)) return raw_pos;
        Point2M best = raw_pos;
        double best_dist = std::numeric_limits<double>::infinity();
        for (int rad = 1; rad <= 30 && (rad - 1) * meta_.resolution_m < best_dist; ++rad) {
            for (int dr = -rad; dr <= rad; ++dr) {
                for (int dc = -rad; dc <= rad; ++dc) {
                    if (std::abs(dr) != rad && std::abs(dc) != rad) continue;
                    const int c = g0.col + dc, r = g0.row + dr;
                    if (c >= 0 && c < meta_.width_px && r >= 0 && r < meta_.height_px) {
                        const Point2M w = gridToWorld(c, r);
                        const double dist = std::hypot(w.x_m - raw_pos.x_m, w.y_m - raw_pos.y_m);
                        if (dist < best_dist && isTraversable(w.x_m, w.y_m) &&
                            isSegmentCollisionFree(raw_pos, w, false)) {
                            best_dist = dist;
                            best = w;
                        }
                    }
                }
            }
        }
        return best;
    }

    void upsertTemporalObstacle(double x_m, double y_m, uint64_t now_ms) override {
        const GridIndex g = worldToGrid(x_m, y_m);
        if (g.col < 0 || g.col >= meta_.width_px || g.row < 0 || g.row >= meta_.height_px) return;
        const double merge_r = std::max(0.0, config_.temporal_obs_cluster_radius_m);
        const double merge_r2 = merge_r * merge_r;

        TempObsRecord* nearest = nullptr;
        double best_d2 = std::numeric_limits<double>::infinity();
        for (auto& rec : temporal_obs_) {
            const double dx = rec.x_m - x_m;
            const double dy = rec.y_m - y_m;
            const double d2 = dx * dx + dy * dy;
            const bool same_cell = (rec.col == g.col && rec.row == g.row);
            if ((same_cell || d2 < merge_r2) && d2 < best_d2) {
                best_d2 = d2;
                nearest = &rec;
            }
        }
        if (nearest != nullptr) {
            nearest->last_seen_ms = now_ms;
            const double new_x = 0.7 * nearest->x_m + 0.3 * x_m;
            const double new_y = 0.7 * nearest->y_m + 0.3 * y_m;
            const GridIndex ng = worldToGrid(new_x, new_y);
            if (ng.col >= 0 && ng.col < meta_.width_px && ng.row >= 0 && ng.row < meta_.height_px) {
                const bool cell_moved = (ng.col != nearest->col || ng.row != nearest->row);
                nearest->x_m = new_x;
                nearest->y_m = new_y;
                nearest->col = ng.col;
                nearest->row = ng.row;
                if (cell_moved) {
                    rebuildTemporalInflation();
                }
            }
            return;
        }
        temporal_obs_.push_back(TempObsRecord{g.col, g.row, x_m, y_m, 1.0, now_ms});
        inflateObstacle(g.col, g.row);
    }

    void decayTemporalObstacles(uint64_t now_ms) override {
        const size_t before = temporal_obs_.size();
        temporal_obs_.erase(
            std::remove_if(temporal_obs_.begin(), temporal_obs_.end(), [&](const TempObsRecord& r) {
                return now_ms > r.last_seen_ms && (now_ms - r.last_seen_ms) > config_.temporal_obs_ttl_ms;
            }),
            temporal_obs_.end());
        if (temporal_obs_.size() != before) {
            rebuildTemporalInflation();
        }
    }

    void clearTemporalObstacles() override {
        temporal_obs_.clear();
        penalties_ = static_penalties_;
    }

    std::vector<DetectedObstacle> activeTemporalObstacles() const override {
        std::vector<DetectedObstacle> out;
        out.reserve(temporal_obs_.size());
        for (const auto& r : temporal_obs_) out.push_back(DetectedObstacle{r.x_m, r.y_m, r.horiz_dist_m});
        return out;
    }

    const std::vector<uint8_t>& rawStaticPixels() const override { return static_pixels_; }

private:
    struct InflationCell {
        int dc;
        int dr;
        double penalty;
    };

    void rebuildTemporalInflation() {
        penalties_ = static_penalties_;
        for (const auto& obs : temporal_obs_) {
            inflateObstacle(obs.col, obs.row);
        }
    }

    void inflateObstacle(int col, int row) {
        for (const auto& offset : kernel_) {
            const int c = col + offset.dc, r = row + offset.dr;
            if (c < 0 || r < 0 || c >= meta_.width_px || r >= meta_.height_px) continue;
            double& cost = penalties_[static_cast<size_t>(r) * meta_.width_px + c];
            cost = std::max(cost, offset.penalty);
        }
    }

    void buildStaticInflation() {
        // Precompute exact radial costs once. The largest penalty is from the nearest obstacle.
        const int W = meta_.width_px, H = meta_.height_px;
        const double core = config_.inflation_core_radius_m;
        const double radius = std::max(core, config_.inflation_cost_radius_m);
        const double range = std::ceil(radius / meta_.resolution_m);
        const int range_x = static_cast<int>(std::min<double>(W - 1, range));
        const int range_y = static_cast<int>(std::min<double>(H - 1, range));
        kernel_.clear();
        for (int dr = -range_y; dr <= range_y; ++dr) {
            for (int dc = -range_x; dc <= range_x; ++dc) {
                const double d = std::hypot(dc, dr) * meta_.resolution_m;
                if (d > core && d >= radius) continue;
                const double cost = d <= core ? 1e9 : 5.0 * std::exp(-6.0 * (d - core));
                kernel_.push_back({dc, dr, cost});
            }
        }

        penalties_.assign(static_pixels_.size(), 0.0);
        for (int r = 0; r < H; ++r) {
            for (int c = 0; c < W; ++c) {
                const size_t id = static_cast<size_t>(r) * W + c;
                if (static_pixels_[id] >= 250) continue;
                penalties_[id] = 1e9;
                // Only boundary pixels can be the nearest obstacle to a free cell.
                if ((c > 0 && static_pixels_[id - 1] >= 250) ||
                    (c + 1 < W && static_pixels_[id + 1] >= 250) ||
                    (r > 0 && static_pixels_[id - W] >= 250) ||
                    (r + 1 < H && static_pixels_[id + W] >= 250)) {
                    inflateObstacle(c, r);
                }
            }
        }
        static_penalties_ = penalties_;
    }

    AlgorithmConfig config_;
    MapMetaInfo meta_;
    std::vector<uint8_t> static_pixels_;
    std::vector<InflationCell> kernel_;
    std::vector<double> static_penalties_;
    std::vector<double> penalties_;
    std::vector<TempObsRecord> temporal_obs_;
};

std::unique_ptr<IGridMapEngine> CreateGridMapEngine() { return std::make_unique<Costmap2D>(); }

}
