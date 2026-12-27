#pragma once

#include <cstddef>
#include <vector>

namespace engine {
struct PointXZ {
    int x, z;
    bool operator==(const PointXZ&) const = default;
};

struct RectXZ {
    PointXZ min, max;
};

// Equal-sized, axis-aligned squares on an integer plane. Centers are unique.
// The caller chooses units, motion, and the order in which bodies move.
class SquareGrid {
public:
    SquareGrid(RectXZ bounds, int half_size, std::vector<RectXZ> walls = {});
    // Remove every moving body and retain the walls and allocated cells.
    void clear();
    [[nodiscard]] bool insert(PointXZ center);
    [[nodiscard]] bool erase(PointXZ center);

    // Move a registered center, trying X then Z. Touching edges are legal.
    // Each axis can advance by at most one body width per call.
    [[nodiscard]] PointXZ slide(PointXZ center, PointXZ delta);

private:
    [[nodiscard]] bool inside(PointXZ center) const;
    [[nodiscard]] std::size_t cell(PointXZ center) const;
    [[nodiscard]] bool vacant(PointXZ center, std::size_t index) const;

    RectXZ limits_;  // Inclusive range of valid centers.
    int width_;
    std::size_t stride_;
    std::vector<RectXZ> walls_;
    std::vector<PointXZ> cells_;
};
}  // namespace engine
