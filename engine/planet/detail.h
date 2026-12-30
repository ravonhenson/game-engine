#pragma once
#include <algorithm>
#include <cstdint>

#include "vector.h"

// Ground shape between the planet's cells. Like the generator, this must give the
// same bits everywhere, because everyone in a world stands on it.
namespace engine::planet::detail {
inline double smooth(double x) {
    x = std::clamp(x, 0., 1.);
    return x * x * (3 - 2 * x);
}
inline std::uint64_t scramble(std::uint64_t v) {
    v = (v ^ (v >> 32)) * 0xd6e8feb86659fd93u;
    v = (v ^ (v >> 32)) * 0xd6e8feb86659fd93u;
    return v ^ (v >> 32);
}
// The size of a value with its fold at zero rounded off, for crests feet can cross.
inline double fold(double x, double round) {
    return std::sqrt(x * x + round * round);
}
struct Corner {
    double share;
    Direction offset;  // From the corner to the point
    std::uint64_t bits;
};
// The eight lattice corners around a point, with shares whose slope and curvature
// vanish where the next cube takes over.
inline std::array<Corner, 8> corners_around(Direction p, std::uint64_t seed) {
    const double i = std::floor(p.x), j = std::floor(p.y), k = std::floor(p.z);
    const Direction f{p.x - i, p.y - j, p.z - k};
    auto fade      = [](double t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    const double u = fade(f.x), v = fade(f.y), w = fade(f.z);
    std::array<Corner, 8> out;
    for (int n = 0; n < 8; ++n) {
        const int a = n & 1, b = n >> 1 & 1, c = n >> 2;
        const auto key = std::uint64_t(std::int64_t(i) + a) * 0x9e3779b97f4a7c15u ^
                         std::uint64_t(std::int64_t(j) + b) * 0xc2b2ae3d27d4eb4fu ^
                         std::uint64_t(std::int64_t(k) + c) * 0x165667b19e3779f9u;
        out[n] = {(a ? u : 1 - u) * (b ? v : 1 - v) * (c ? w : 1 - w),
                  {f.x - a, f.y - b, f.z - c},
                  scramble(key + seed)};
    }
    return out;
}
// Gradient noise, about -0.7 to 0.7 with an average of zero.
inline double noise(Direction p, std::uint64_t seed) {
    double sum = 0;
    for (const auto& [share, o, bits] : corners_around(p, seed)) {
        // One of the twelve directions toward the edges of a cube.
        const double s = bits & 1 ? 1 : -1, t = bits & 2 ? 1 : -1;
        const auto axis = (bits >> 2 & 0xffff) % 3;
        sum += share * (axis == 0   ? s * o.x + t * o.y
                        : axis == 1 ? s * o.y + t * o.z
                                    : s * o.z + t * o.x);
    }
    return sum;
}
// Three independent noises at once, for the price of little more than one.
inline Direction noises(Direction p, std::uint64_t seed) {
    double sum[3]{};
    for (const auto& [share, o, bits] : corners_around(p, seed))
        for (int i = 0; i < 3; ++i) {
            const auto b   = bits >> 20 * i;
            const double s = b & 1 ? 1 : -1, t = b & 2 ? 1 : -1;
            const auto axis = (b >> 2 & 0xffff) % 3;
            sum[i] += share * (axis == 0   ? s * o.x + t * o.y
                               : axis == 1 ? s * o.y + t * o.z
                                           : s * o.z + t * o.x);
        }
    return {sum[0], sum[1], sum[2]};
}
// Furrows across a direction, from -1 to 1. Each corner lays its own evenly spaced
// furrows and the blend between them makes the furrows fork and join.
inline double furrows(Direction p, Direction across, std::uint64_t seed) {
    double sum = 0;
    for (const auto& [share, o, bits] : corners_around(p, seed)) {
        double t = dot(o, across) * 1.7 + double(bits >> 40) * 0x1p-24;
        t -= std::floor(t);
        // Two parabolas in place of a cosine.
        const double x = 2 * t - 1, y = std::abs(x);
        sum += share * (y < .5 ? 4 * x * x - 1 : 1 - 4 * (1 - y) * (1 - y)) * -1;
    }
    return sum;
}
}  // namespace engine::planet::detail
