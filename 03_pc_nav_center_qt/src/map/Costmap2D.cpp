/**
 * @file Costmap2D.cpp
 * @brief 多层二维栅格代价地图骨架实现 (成员 B 负责完善安全膨胀层与 Bresenham 射线)
 */

#include <cmath>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class Costmap2D final : public IGridMapEngine {
public:
    bool loadFromYaml(const std::string& /*yaml_file_path*/,
                      const AlgorithmConfig& config) override {
        config_ = config;
        // TODO(成员 B): 解析 map.yaml 与 P5/P2 map.pgm，执行距离变换生成安全膨胀代价层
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
        if (g.col < 0 || g.col >= meta_.width_px || g.row < 0 || g.row >= meta_.height_px) {
            return false;
        }
        return static_pixels_[static_cast<size_t>(g.row * meta_.width_px + g.col)] >= 250;
    }

    double traversalPenaltyCost(int /*col*/, int /*row*/) const override {
        // TODO(成员 B): 返回指数衰减膨胀代价 C_inflate(d)
        return 0.0;
    }

    bool isSegmentCollisionFree(Point2M /*from*/, Point2M /*to*/,
                                bool /*check_temporal_obs*/) const override {
        // TODO(成员 B): 实现 Bresenham 栅格线段碰撞检查
        return true;
    }

    double raycastStaticWallDist(Point2M /*origin*/, double /*angle_rad*/,
                                 double max_range_m) const override {
        // TODO(成员 B): 沿 angle_rad 虚拟射线投射求已知墙面距离
        return max_range_m;
    }

    Point2M snapToNearestSafePoint(Point2M raw_pos) const override {
        // TODO(成员 B): 局部 BFS 搜索最近安全可通行栅格中心
        return raw_pos;
    }

    void upsertTemporalObstacle(double x_m, double y_m, uint64_t /*now_ms*/) override {
        // TODO(成员 B): 网格去重、多帧置信度累加与时间戳刷新
        temporal_obs_.push_back(DetectedObstacle{x_m, y_m, 1.0, 1.0});
    }

    void decayTemporalObstacles(uint64_t /*now_ms*/) override {
        // TODO(成员 B): 移除超过 config_.temporal_obs_ttl_ms 的过期临时障碍
    }

    void clearTemporalObstacles() override { temporal_obs_.clear(); }

    std::vector<DetectedObstacle> activeTemporalObstacles() const override {
        return temporal_obs_;
    }

    const std::vector<uint8_t>& rawStaticPixels() const override { return static_pixels_; }

private:
    AlgorithmConfig config_;
    MapMetaInfo meta_;
    std::vector<uint8_t> static_pixels_;
    std::vector<DetectedObstacle> temporal_obs_;
};

std::unique_ptr<IGridMapEngine> CreateGridMapEngine() {
    return std::make_unique<Costmap2D>();
}

}  // namespace pathguard
