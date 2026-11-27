#include <cmath>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class Costmap2D final : public IGridMapEngine {
public:
    bool loadFromYaml(const std::string& /*yaml_file_path*/, const AlgorithmConfig& config) override {
        config_ = config;
        // TODO(成员 1): 解析 .yaml 与 .pgm，计算距离变换安全膨胀层
        meta_ = MapMetaInfo{320, 200, 0.05, 0.0, 0.0};
        static_pixels_.assign(static_cast<size_t>(meta_.width_px * meta_.height_px), 254);
        return true;
    }
    MapMetaInfo metaInfo() const override { return meta_; }
    GridIndex worldToGrid(double x_m, double y_m) const override {
        const int col = static_cast<int>(std::floor((x_m - meta_.origin_x_m) / meta_.resolution_m));
        const int row = meta_.height_px - 1 -
                        static_cast<int>(std::floor((y_m - meta_.origin_y_m) / meta_.resolution_m));
        return GridIndex{col, row};
    }
    Point2M gridToWorld(int col, int row) const override {
        return Point2M{
            meta_.origin_x_m + (col + 0.5) * meta_.resolution_m,
            meta_.origin_y_m + (meta_.height_px - 1 - row + 0.5) * meta_.resolution_m
        };
    }
    bool isTraversable(double x_m, double y_m) const override {
        const GridIndex g = worldToGrid(x_m, y_m);
        if (g.col < 0 || g.col >= meta_.width_px || g.row < 0 || g.row >= meta_.height_px) return false;
        return static_pixels_[static_cast<size_t>(g.row * meta_.width_px + g.col)] >= 250;
    }
    double traversalPenaltyCost(int, int) const override { return 0.0; }
    bool isSegmentCollisionFree(Point2M, Point2M, bool) const override { return true; }
    double raycastStaticWallDist(Point2M, double, double max_range_m) const override { return max_range_m; }
    Point2M snapToNearestSafePoint(Point2M raw_pos) const override { return raw_pos; }
    void upsertTemporalObstacle(double x_m, double y_m, uint64_t) override {
        temporal_obs_.push_back(DetectedObstacle{x_m, y_m, 1.0});
    }
    void decayTemporalObstacles(uint64_t) override {}
    void clearTemporalObstacles() override { temporal_obs_.clear(); }
    std::vector<DetectedObstacle> activeTemporalObstacles() const override { return temporal_obs_; }
    const std::vector<uint8_t>& rawStaticPixels() const override { return static_pixels_; }

private:
    AlgorithmConfig config_;
    MapMetaInfo meta_;
    std::vector<uint8_t> static_pixels_;
    std::vector<DetectedObstacle> temporal_obs_;
};

std::unique_ptr<IGridMapEngine> CreateGridMapEngine() { return std::make_unique<Costmap2D>(); }

}  // namespace pathguard