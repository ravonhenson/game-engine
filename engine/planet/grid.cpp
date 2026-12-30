#include <stdexcept>
#include <utility>

#include "vector.h"

namespace engine::planet {
namespace {
using Face = std::array<std::int32_t, 3>;

std::vector<Direction> icosahedron() {
    const double golden = (1 + std::sqrt(5.)) / 2;
    std::vector<Direction> points;
    for (double a : {-1., 1.})
        for (double b : {-golden, golden}) {
            points.push_back(normalize({0, a, b}));
            points.push_back(normalize({a, b, 0}));
            points.push_back(normalize({b, 0, a}));
        }
    return points;
}
std::vector<Face> hull(const std::vector<Direction>& p) {
    std::vector<Face> faces;
    auto adjacent = [&](int a, int b) { return dot(p[a], p[b]) > .4; };
    for (int a = 0; a < 12; ++a)
        for (int b = a + 1; b < 12; ++b)
            for (int c = b + 1; c < 12; ++c) {
                if (!adjacent(a, b) || !adjacent(b, c) || !adjacent(c, a)) continue;
                if (dot(cross(p[b] - p[a], p[c] - p[a]), p[a]) > 0)
                    faces.push_back({a, b, c});
                else
                    faces.push_back({a, c, b});
            }
    return faces;
}
}  // namespace

const std::vector<std::array<Direction, 3>>& base_faces() {
    static const auto faces = [] {
        const auto points = icosahedron();
        std::vector<std::array<Direction, 3>> corners;
        for (auto [a, b, c] : hull(points))
            corners.push_back({points[a], points[b], points[c]});
        return corners;
    }();
    return faces;
}

Grid::Grid(int level) {
    if (level < 0 || level > max_level) throw std::invalid_argument("invalid planet grid level");
    cells      = icosahedron();
    auto faces = hull(cells);
    cells.reserve(count(level));
    parents.assign(12, {-1, -1});
    parents.reserve(count(level));
    for (int step = 0; step < level; ++step) {
        // Each vertex records the midpoints of edges to higher-numbered vertices.
        struct Split {
            std::int32_t other = -1, middle = -1;
        };
        std::vector<std::array<Split, 6>> splits(cells.size());
        auto split = [&](std::int32_t a, std::int32_t b) {
            if (a > b) std::swap(a, b);
            for (auto& s : splits[a]) {
                if (s.other == b) return s.middle;
                if (s.other >= 0) continue;
                s = {b, std::int32_t(cells.size())};
                cells.push_back(normalize(cells[a] + cells[b]));
                parents.push_back({a, b});
                return s.middle;
            }
            throw std::logic_error("planet grid vertex has too many edges");
        };
        std::vector<Face> next;
        next.reserve(faces.size() * 4);
        for (auto [a, b, c] : faces) {
            const auto ab = split(a, b), bc = split(b, c), ca = split(c, a);
            next.push_back({a, ab, ca});
            next.push_back({b, bc, ab});
            next.push_back({c, ca, bc});
            next.push_back({ab, bc, ca});
        }
        faces = std::move(next);
    }
    neighbors.assign(cells.size(), {-1, -1, -1, -1, -1, -1});
    areas.assign(cells.size(), 0);
    auto link = [&](std::int32_t a, std::int32_t b) {
        for (auto& n : neighbors[a]) {
            if (n == b) return;
            if (n < 0) {
                n = b;
                return;
            }
        }
    };
    double total = 0;
    for (auto [a, b, c] : faces) {
        const double area = length(cross(cells[b] - cells[a], cells[c] - cells[a]));
        for (auto i : {a, b, c})
            areas[i] += area;
        total += area * 3;
        link(a, b), link(b, a), link(b, c), link(c, b), link(c, a), link(a, c);
    }
    for (auto& area : areas)
        area /= total;
}

std::int32_t Grid::nearest(Direction direction, std::int32_t start) const {
    auto best    = start;
    double score = dot(cells.at(start), direction);
    for (bool moved = true; moved;) {
        moved = false;
        for (auto n : neighbors[best]) {
            if (n < 0) continue;
            const double d = dot(cells[n], direction);
            if (d > score) {
                score = d;
                best  = n;
                moved = true;
            }
        }
    }
    return best;
}
}  // namespace engine::planet
