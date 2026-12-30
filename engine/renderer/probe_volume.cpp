#include "engine/probe_volume.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>

namespace engine {
// std430 layout in shaders/probes.glsl.
static_assert(sizeof(ProbeLight) == 48 && offsetof(ProbeLight, bounce) == 16 &&
              offsetof(ProbeLight, emitters) == 32);
static_assert(sizeof(ProbeDistance) == 8 && offsetof(Probe, distance) == 1728 &&
              sizeof(Probe) == 2880);

namespace {
bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
bool radiance(Vec3 v) {
    return finite(v) && v.x >= 0 && v.y >= 0 && v.z >= 0;
}
Vec3 normalized(Vec3 v) {
    const float l2 = dot(v, v);
    return l2 > 1.e-20f && std::isfinite(l2) ? v * (1 / std::sqrt(l2)) : Vec3{};
}
float fold(float a, float b) {
    return std::copysign(1 - std::abs(b), a < 0 ? -1.f : 1.f);
}

struct Filter {
    std::array<uint32_t, 4> indices;
    std::array<float, 4> weights;
};
// Reflect over each octahedral seam, including the shared south pole.
Filter filter(Vec3 d, int side) {
    const float inv = 1 / (std::abs(d.x) + std::abs(d.y) + std::abs(d.z));
    float u = d.x * inv, v = d.y * inv;
    if (d.z < 0) {
        const float x = fold(u, v);
        v             = fold(v, u);
        u             = x;
    }
    u           = (u * .5f + .5f) * side - .5f;
    v           = (v * .5f + .5f) * side - .5f;
    const int x = int(std::floor(u)), y = int(std::floor(v));
    const float a = u - x, b = v - y;
    auto index = [side](int i, int j) {
        if (i < 0 || i >= side) {
            i = std::clamp(i, 0, side - 1);
            j = side - 1 - j;
        }
        if (j < 0 || j >= side) {
            j = std::clamp(j, 0, side - 1);
            i = side - 1 - i;
        }
        return uint32_t(i + j * side);
    };
    return {{index(x, y), index(x + 1, y), index(x, y + 1), index(x + 1, y + 1)},
            {(1 - a) * (1 - b), a * (1 - b), (1 - a) * b, a * b}};
}
float visibility(const Probe& probe, Vec3 delta, float distance) {
    if (distance <= 1.e-10f) return 1;
    const auto f = filter(delta, Probe::distance_side);
    float mean = 0, square = 0;
    for (unsigned k = 0; k < 4; ++k) {
        const auto m = probe.distance[f.indices[k]];
        mean += f.weights[k] * m.mean;
        square += f.weights[k] * m.square;
    }
    if (distance <= mean) return 1;
    const float variance = std::max(0.f, square - mean * mean);
    const float gap      = distance - mean;
    const float p        = variance / (variance + gap * gap);
    // Suppress the long tail of the one-sided Chebyshev bound.
    return p * p * p;
}
}  // namespace

uint32_t ProbeGrid::size() const {
    if (!finite(origin) || !std::isfinite(spacing) || spacing < 1.e-8f ||
        spacing > std::sqrt(std::numeric_limits<float>::max()) * .25f)
        throw std::invalid_argument("invalid probe grid origin or spacing");
    uint32_t count = 1;
    for (auto n : counts) {
        if (n < 2 || n > UINT32_MAX / sizeof(Probe) / count)
            throw std::invalid_argument("invalid probe grid dimensions");
        count *= n;
    }
    const auto end = center(count - 1);
    if (!finite(end) || end.x <= origin.x || end.y <= origin.y || end.z <= origin.z)
        throw std::invalid_argument("unrepresentable probe grid extent");
    return count;
}

Vec3 ProbeGrid::center(uint32_t index) const {
    const auto [x, y, z] = counts;
    if (!x || !y || index / x / y >= z) throw std::out_of_range("invalid probe index");
    return origin + Vec3{float(index % x), float(index / x % y), float(index / x / y)} * spacing;
}

ProbeVolume::ProbeVolume(ProbeGrid grid, std::vector<Probe> data)
    : grid_(grid), data_(std::move(data)) {
    if (grid_.size() != data_.size())
        throw std::invalid_argument("probe count does not match grid");
    for (const auto& p : data_) {
        for (const auto& c : p.light)
            if (!radiance(c.sky) || !radiance(c.bounce) || !radiance(c.emitters))
                throw std::invalid_argument("invalid probe radiance");
        for (auto m : p.distance)
            if (!std::isfinite(m.mean) || !std::isfinite(m.square) || m.mean < 0 || m.square < 0 ||
                m.square < m.mean * m.mean * (1 - 1.e-5f))
                throw std::invalid_argument("invalid probe distance moments");
    }
}

Vec3 ProbeVolume::direction(uint32_t texel, uint32_t side) {
    if (!side || texel / side >= side) throw std::out_of_range("invalid probe texel");
    float x       = 2 * (float(texel % side) + .5f) / side - 1;
    float y       = 2 * (float(texel / side) + .5f) / side - 1;
    const float z = 1 - std::abs(x) - std::abs(y);
    return normalized(z < 0 ? Vec3{fold(x, y), fold(y, x), z} : Vec3{x, y, z});
}

ProbeLookup ProbeVolume::lookup(Vec3 position, Vec3 normal, Vec3 geometric_normal) const {
    ProbeLookup result;
    const auto [nx, ny, nz] = grid_.counts;
    const auto p            = (position + grid_.origin * (-1)) * (1 / grid_.spacing);
    const Vec3 n = normalized(normal), ng = normalized(geometric_normal);
    if (!finite(p) || n == Vec3{} || ng == Vec3{} || p.x < -.5f || p.y < -.5f || p.z < -.5f ||
        p.x > nx - .5f || p.y > ny - .5f || p.z > nz - .5f)
        return result;
    result.covered  = true;
    const Vec3 q    = p + ng * .12f;
    const auto base = [](float t, uint32_t count) {
        return uint32_t(std::clamp(t, 0.f, float(count - 2)));
    };
    const auto x = base(q.x, nx), y = base(q.y, ny), z = base(q.z, nz);
    const float a = std::clamp(q.x - x, 0.f, 1.f), b = std::clamp(q.y - y, 0.f, 1.f),
                c = std::clamp(q.z - z, 0.f, 1.f);
    const auto f  = filter(n, Probe::light_side);
    for (unsigned i = 0; i < 8; ++i) {
        float w = (i & 1 ? a : 1 - a) * (i & 2 ? b : 1 - b) * (i & 4 ? c : 1 - c);
        if (w <= 0) continue;
        const auto u = x + (i & 1), v = y + ((i >> 1) & 1), t = z + (i >> 2);
        const auto& probe = data_[u + nx * (v + ny * t)];
        const Vec3 delta  = q + Vec3{-float(u), -float(v), -float(t)};
        const float len   = std::sqrt(dot(delta, delta));
        const float vis   = visibility(probe, delta, len * grid_.spacing);
        // Discard weak evidence before renormalizing. Otherwise a single
        // barely visible corner can contribute its entire radiance across a wall.
        if (vis < .1f) continue;
        // Measure signed distance to the receiver plane in cell units. A
        // cosine to the biased point gives probes behind a flat surface more
        // influence near cell corners, imprinting the lattice on the wall.
        const float side  = dot(Vec3{float(u), float(v), float(t)} + p * (-1), ng);
        const float front = std::clamp((side + .05f) / .3f, 0.f, 1.f);
        w *= vis * (.005f + .995f * front * front * (3 - 2 * front));
        for (unsigned k = 0; k < 4; ++k) {
            const auto& l         = probe.light[f.indices[k]];
            const float s         = w * f.weights[k];
            result.light.sky      = result.light.sky + l.sky * s;
            result.light.bounce   = result.light.bounce + l.bounce * s;
            result.light.emitters = result.light.emitters + l.emitters * s;
        }
        result.weight += w;
    }
    if (result.weight > 0) {
        const float inv = 1 / result.weight;
        result.light    = {result.light.sky * inv, result.light.bounce * inv,
                           result.light.emitters * inv};
    }
    return result;
}
}  // namespace engine
