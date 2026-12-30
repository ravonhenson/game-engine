#include "bvh.h"

namespace engine::trace::detail {
namespace {
constexpr unsigned bins = 16;
struct Bin {
    Bounds bounds;
    uint32_t count = 0;
    void add(const Bin& b) {
        bounds.add(b.bounds);
        count += b.count;
    }
    float cost() const { return bounds.area() * count; }
};
struct Axis {
    unsigned k{};
    float start{}, length{};
    unsigned index(Vec3 center) const {
        const float coord = (get(center, k) - start) / length;
        return std::min(unsigned(sat(coord) * bins), bins - 1);
    }
};
struct Item {
    Bounds bounds;
    Vec3 center;
    uint32_t source;
};
struct Builder {
    std::vector<Hierarchy::Node>& nodes;
    std::vector<Item> entries;
    void split(uint32_t dest, uint32_t first, uint32_t end, unsigned level) {
        Bounds bounds, centers;
        for (uint32_t i = first; i < end; ++i) {
            bounds.add(entries[i].bounds);
            centers.add(entries[i].center);
        }
        const auto n = end - first;
        // Pad thin or axis-aligned boxes by a few rounding units.
        const Vec3 margin = high(high(abs3(bounds.lo), abs3(bounds.hi)), one * 1.e-6f) * 4.8e-7f;
        nodes[dest]       = {{bounds.lo - margin, bounds.hi + margin}, first, n};
        if (n <= 4 || level >= 60) return;

        float best = infinity;
        Axis chosen{};
        unsigned boundary = 0;
        for (unsigned k = 0; k < 3; ++k) {
            const Axis axis{k, get(centers.lo, k), get(centers.hi, k) - get(centers.lo, k)};
            if (!(axis.length > 0)) continue;
            std::array<Bin, bins> cells{};
            for (uint32_t i = first; i < end; ++i) {
                auto& cell = cells[axis.index(entries[i].center)];
                cell.bounds.add(entries[i].bounds);
                ++cell.count;
            }
            Bin right;
            std::array<float, bins> cost{};
            for (unsigned i = bins - 1; i > 0; --i) {
                right.add(cells[i]);
                cost[i] = right.cost();
            }
            Bin left;
            for (unsigned i = 1; i < bins; ++i) {
                left.add(cells[i - 1]);
                const float c = cost[i] + left.cost();
                if (c < best) {
                    best     = c;
                    chosen   = axis;
                    boundary = i;
                }
            }
        }
        if (n <= 12 && best >= bounds.area() * (n - 1)) return;
        uint32_t middle = first;
        if (boundary && level < 48) {
            const auto it =
                std::partition(entries.begin() + first, entries.begin() + end,
                               [&](const Item& e) { return chosen.index(e.center) < boundary; });
            middle = uint32_t(it - entries.begin());
        }
        if (middle == first || middle == end) middle = first + n / 2;
        const auto child  = uint32_t(nodes.size());
        nodes[dest].first = child;
        nodes[dest].count = 0;
        nodes.resize(child + 2);
        split(child, first, middle, level + 1);
        split(child + 1, middle, end, level + 1);
    }
};
}  // namespace

std::vector<uint32_t> Hierarchy::build(std::span<const Bounds> boxes) {
    nodes.clear();
    if (boxes.empty()) return {};
    require(boxes.size() <= UINT32_MAX / 2, "Too many primitives for the reference BVH");
    Builder builder{nodes, {}};
    builder.entries.reserve(boxes.size());
    for (uint32_t i = 0; i < boxes.size(); ++i) {
        const auto& b = boxes[i];
        require(finite(b.lo) && finite(b.hi) && finite(b.hi - b.lo), "Invalid BVH bounds");
        builder.entries.push_back({b, b.center(), i});
    }
    nodes.reserve(boxes.size());
    nodes.emplace_back();
    builder.split(0, 0, uint32_t(boxes.size()), 0);
    std::vector<uint32_t> order;
    order.reserve(boxes.size());
    for (const auto& item : builder.entries)
        order.push_back(item.source);
    return order;
}
}  // namespace engine::trace::detail
