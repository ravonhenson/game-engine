#pragma once
#include <array>
#include <vector>

#include "engine/engine.h"
#include "engine/planet_math.h"
#include "engine/surface.h"

namespace engine::planet {
// Water surfaces of rivers, as strips along their course.
struct Ribbon {
    std::vector<SurfaceVertex> vertices;
    std::vector<std::uint32_t> indices;

    struct Point {
        Vec3 place;
        double depth;  // Of the water, negative where the ground rises over it
    };
    // Row receives the middle of the river on the grid, the step to its left bank and the
    // level of the water, and returns an array of points from the right to the left.
    void add(const Stream& stream, float temperature, int steps, auto row) {
        const auto& p = stream.points;
        // The direction of the curve at each point, so that bends meet without a gap.
        auto heading = [&](int i) {
            constexpr int last = Stream::pieces;
            if (i == 0) return p[1] * 4 - p[0] * 3 - p[2];
            if (i == last) return p[last] * 3 - p[last - 1] * 4 + p[last - 2];
            return p[i + 1] - p[i - 1];
        };
        std::uint32_t last = 0;
        for (int s = 0; s <= steps; ++s) {
            const double at   = double(s) * Stream::pieces / steps;
            const int i       = std::min(int(at), Stream::pieces - 1);
            const double t    = at - i;
            auto mix          = [&](const auto& v) { return v[i] * (1 - t) + v[i + 1] * t; };
            const auto middle = normalize(mix(p));
            const auto way    = heading(i) * (1 - t) + heading(i + 1) * t;
            const auto left   = normalize(cross(middle, way));
            const auto first  = std::uint32_t(vertices.size());
            // Water carries no rain, so a rain of one marks a river, without a shore of its own.
            const double width = mix(stream.widths);
            const auto points  = row(middle, left * (width / 2), mix(stream.levels));
            for (std::size_t k = 0; k < points.size(); ++k) {
                const auto& [place, depth] = points[k];
                const float across         = 2.f * float(k) / float(points.size() - 1) - 1.f;
                vertices.push_back({place, {temperature, 1, float(-depth)}, float(width), across});
            }
            for (std::uint32_t k = 0; s && k + 1 < points.size(); ++k)
                indices.insert(indices.end(), {last + k, last + k + 1, first + k, first + k,
                                               last + k + 1, first + k + 1});
            last = first;
        }
    }
};
}  // namespace engine::planet
