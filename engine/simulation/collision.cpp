#include "engine/collision.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <utility>

namespace engine {
namespace {
// Every valid center is at least half_size above the minimum coordinate.
constexpr PointXZ empty{std::numeric_limits<int>::min(), 0};
using Wide = std::int64_t;
}  // namespace

SquareGrid::SquareGrid(RectXZ bounds, int half_size, std::vector<RectXZ> walls)
    : walls_(std::move(walls)) {
    const Wide dx    = Wide(bounds.max.x) - bounds.min.x;
    const Wide dz    = Wide(bounds.max.z) - bounds.min.z;
    const Wide width = 2 * Wide(half_size);
    if (width <= 0 || width > std::numeric_limits<int>::max() || dx < width || dz < width)
        throw std::invalid_argument("invalid grid dimensions");
    // Expand walls once into open rectangles of forbidden center positions.
    for (auto& wall : walls_) {
        if (wall.min.x >= wall.max.x || wall.min.z >= wall.max.z)
            throw std::invalid_argument("invalid wall rectangle");
        wall.min.x = int(std::max<Wide>(bounds.min.x, Wide(wall.min.x) - half_size));
        wall.min.z = int(std::max<Wide>(bounds.min.z, Wide(wall.min.z) - half_size));
        wall.max.x = int(std::min<Wide>(bounds.max.x, Wide(wall.max.x) + half_size));
        wall.max.z = int(std::min<Wide>(bounds.max.z, Wide(wall.max.z) + half_size));
    }
    width_  = static_cast<int>(width);
    limits_ = {{bounds.min.x + half_size, bounds.min.z + half_size},
               {bounds.max.x - half_size, bounds.max.z - half_size}};
    // One empty border cell on every side keeps all nine neighbor reads in bounds.
    stride_                = dx / width + 2;
    const std::size_t rows = dz / width + 2;
    if (rows > cells_.max_size() / stride_) throw std::length_error("grid too large");
    cells_.assign(stride_ * rows, empty);
}

void SquareGrid::clear() {
    std::fill(cells_.begin(), cells_.end(), empty);
}

bool SquareGrid::inside(PointXZ p) const {
    return p.x >= limits_.min.x && p.x <= limits_.max.x && p.z >= limits_.min.z &&
           p.z <= limits_.max.z;
}

std::size_t SquareGrid::cell(PointXZ p) const {
    const auto x = static_cast<unsigned>(Wide(p.x) - limits_.min.x) / width_;
    const auto z = static_cast<unsigned>(Wide(p.z) - limits_.min.z) / width_;
    return (1 + z) * stride_ + 1 + x;
}

bool SquareGrid::vacant(PointXZ p, std::size_t index) const {
    for (const auto& wall : walls_) {
        if (p.z > wall.min.z && p.z < wall.max.z && p.x > wall.min.x && p.x < wall.max.x)
            return false;
    }
    // A cell is one body width, so any overlap must be in this 3x3 neighborhood.
    auto start = index - stride_ - 1;
    for (int row = 0; row < 3; ++row, start += stride_) {
        for (int col = 0; col < 3; ++col) {
            const auto other = cells_[start + col];
            if (other.x != empty.x && std::abs(Wide(other.x) - p.x) < width_ &&
                std::abs(Wide(other.z) - p.z) < width_)
                return false;
        }
    }
    return true;
}

bool SquareGrid::insert(PointXZ p) {
    if (!inside(p)) return false;
    const auto index = cell(p);
    if (!vacant(p, index)) return false;
    cells_[index] = p;
    return true;
}

bool SquareGrid::erase(PointXZ p) {
    if (!inside(p)) return false;
    auto& slot = cells_[cell(p)];
    if (slot != p) return false;
    slot = empty;
    return true;
}

PointXZ SquareGrid::slide(PointXZ p, PointXZ delta) {
    if (std::abs(Wide(delta.x)) > width_ || std::abs(Wide(delta.z)) > width_)
        throw std::invalid_argument("motion exceeds one body width");
    if (!inside(p)) throw std::invalid_argument("center outside grid");
    auto index = cell(p);
    if (cells_[index] != p) throw std::invalid_argument("missing body at center");
    cells_[index] = empty;
    auto attempt  = [&](PointXZ next) {
        const auto dest = cell(next);
        if (vacant(next, dest)) {
            p     = next;
            index = dest;
        }
    };
    const Wide x = Wide(p.x) + delta.x, z = Wide(p.z) + delta.z;
    if (delta.x && x >= limits_.min.x && x <= limits_.max.x) attempt({int(x), p.z});
    if (delta.z && z >= limits_.min.z && z <= limits_.max.z) attempt({p.x, int(z)});
    cells_[index] = p;
    return p;
}
}  // namespace engine
