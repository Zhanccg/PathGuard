#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include "pathguard/core_interfaces.h"

namespace pathguard::detail {

constexpr double kBlockedPenalty = 1e8;

// Walk grid boundaries in order (DDA). Integrate each cell's cost over the
// length inside it. A corner has zero length but must still clear both sides.
inline double segmentCost(const IGridMapEngine& map, Point2M from, Point2M to,
                          bool check_temporal_obs = true) {
    constexpr double inf = std::numeric_limits<double>::infinity();
    const auto meta = map.metaInfo();
    auto cell = map.worldToGrid(from.x_m, from.y_m);
    const auto end = map.worldToGrid(to.x_m, to.y_m);
    auto inside = [&](GridIndex g) {
        return g.col >= 0 && g.col < meta.width_px && g.row >= 0 && g.row < meta.height_px;
    };
    if (!inside(cell) || !inside(end)) return inf;

    auto penalty = [&](int c, int r) {
        if (check_temporal_obs) return map.traversalPenaltyCost(c, r);
        return map.rawStaticPixels()[r * meta.width_px + c] < 250 ? inf : 0.0;
    };
    const auto center = map.gridToWorld(cell.col, cell.row);
    const double dx = to.x_m - from.x_m, dy = to.y_m - from.y_m;
    const int dc = dx > 0 ? 1 : -1;
    const int dr = dy > 0 ? -1 : 1;  // Image rows increase downwards.
    const double size = meta.resolution_m;
    // On a grid line the segment belongs to both adjacent cells.
    const bool along_col = dx == 0 && dy != 0 &&
        std::abs(std::abs(from.x_m - center.x_m) / size - 0.5) < 1e-12;
    const bool along_row = dy == 0 && dx != 0 &&
        std::abs(std::abs(from.y_m - center.y_m) / size - 0.5) < 1e-12;
    const int side_col = cell.col + (from.x_m < center.x_m ? -1 : 1);
    const int side_row = cell.row + (from.y_m < center.y_m ? 1 : -1);
    const double step_x = dx == 0 ? inf : size / std::abs(dx);
    const double step_y = dy == 0 ? inf : size / std::abs(dy);
    double tx = cell.col == end.col ? inf : (center.x_m + dc * size * 0.5 - from.x_m) / dx;
    double ty = cell.row == end.row ? inf : (center.y_m - dr * size * 0.5 - from.y_m) / dy;

    double t = 0.0, cost = 0.0;
    for (;;) {
        double pen = penalty(cell.col, cell.row);
        if (along_col && side_col >= 0 && side_col < meta.width_px) {
            pen = std::max(pen, penalty(side_col, cell.row));
        }
        if (along_row && side_row >= 0 && side_row < meta.height_px) {
            pen = std::max(pen, penalty(cell.col, side_row));
        }
        if (pen >= kBlockedPenalty) return inf;
        const double next = std::clamp(std::min(tx, ty), t, 1.0);
        cost += (next - t) * (1.0 + pen);
        if (cell == end) return cost * std::hypot(dx, dy);

        const bool cross_x = tx <= ty + 1e-12;
        const bool cross_y = ty <= tx + 1e-12;
        if (cross_x && cross_y &&
            (penalty(cell.col + dc, cell.row) >= kBlockedPenalty ||
             penalty(cell.col, cell.row + dr) >= kBlockedPenalty)) {
            return inf;
        }
        if (cross_x) {
            cell.col += dc;
            tx = cell.col == end.col ? inf : tx + step_x;
        }
        if (cross_y) {
            cell.row += dr;
            ty = cell.row == end.row ? inf : ty + step_y;
        }
        t = next;
    }
}

}  // namespace pathguard::detail
