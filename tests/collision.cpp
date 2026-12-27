#include "engine/collision.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
using namespace engine;

// Reference implementation checks every square independently of the grid.
bool compare_grid() {
    SquareGrid grid({{-21, -10}, {48, 29}}, 2, {{{5, -5}, {6, 20}}});
    std::vector<PointXZ> bodies;
    for (int z = -8; z <= 27; z += 5) {
        for (int x = -19; x <= 46; x += 5) {
            const bool overlaps_wall = x > 3 && x < 8 && z > -7 && z < 22;
            const bool inserted      = grid.insert({x, z});
            if (inserted == overlaps_wall) return false;
            if (inserted) bodies.push_back({x, z});
        }
    }
    std::mt19937 rng(42);
    for (int n = 0; n < 20000; ++n) {
        auto& body = bodies[rng() % bodies.size()];
        const PointXZ delta{int(rng() % 9) - 4, int(rng() % 9) - 4};
        auto vacant = [&](PointXZ p) {
            if (p.x < -19 || p.x > 46 || p.z < -8 || p.z > 27) return false;
            if (p.x > 3 && p.x < 8 && p.z > -7 && p.z < 22) return false;
            return std::ranges::none_of(bodies, [&](const PointXZ& other) {
                return &other != &body && std::abs(other.x - p.x) < 4 &&
                       std::abs(other.z - p.z) < 4;
            });
        };
        PointXZ expected = body;
        if (vacant({body.x + delta.x, body.z})) expected.x += delta.x;
        if (vacant({expected.x, body.z + delta.z})) expected.z += delta.z;
        body = grid.slide(body, delta);
        if (body != expected) return false;
    }
    return true;
}
}  // namespace

int main() {
    SquareGrid grid({{0, 0}, {20, 12}}, 2, {{{8, 0}, {9, 6}}});
    if (!grid.insert({2, 2}) || !grid.insert({6, 2}) || grid.insert({7, 2})) return 1;
    if (grid.insert({2, 5}) || grid.erase({3, 2}) || grid.insert({1, 8})) return 2;
    if (grid.slide({6, 2}, {4, 4}) != PointXZ{6, 6}) return 3;
    if (grid.slide({6, 6}, {4, 2}) != PointXZ{6, 8}) return 4;
    if (grid.slide({6, 8}, {4, 0}) != PointXZ{10, 8}) return 5;
    try {
        (void)grid.slide({10, 8}, {5, 0});
        return 6;
    } catch (const std::invalid_argument&) {
    }
    if (!grid.erase({10, 8}) || grid.erase({10, 8})) return 7;
    grid.clear();
    if (!grid.insert({2, 2}) || grid.insert({8, 2}) || grid.insert({1, 8})) return 14;
    try {
        (void)grid.slide({10, 8}, {1, 0});
        return 8;
    } catch (const std::invalid_argument&) {
    }
    try {
        SquareGrid invalid({{0, 0}, {3, 7}}, 2);
        return 9;
    } catch (const std::invalid_argument&) {
    }
    constexpr int low  = std::numeric_limits<int>::min();
    constexpr int high = std::numeric_limits<int>::max();
    SquareGrid edge({{low, high - 4}, {low + 4, high}}, 2);
    const PointXZ center{low + 2, high - 2};
    if (!edge.insert(center) || edge.slide(center, {-4, 4}) != center) return 10;
    if (!compare_grid()) {
        std::cerr << "Collision grid diverged from reference solver\n";
        return 11;
    }
    try {
        SquareGrid invalid({{0, 0}, {8, 8}}, 0);
        return 12;
    } catch (const std::invalid_argument&) {
    }
    try {
        SquareGrid invalid({{0, 0}, {8, 8}}, 1, {{{2, 2}, {2, 4}}});
        return 13;
    } catch (const std::invalid_argument&) {
    }
}
