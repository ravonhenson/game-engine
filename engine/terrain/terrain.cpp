#include "engine/terrain.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "engine/transform.h"

namespace engine::terrain {
namespace {
float lattice(int x, int z, unsigned seed) {
    uint32_t v = uint32_t(x) * 0x8da6b343u ^ uint32_t(z) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    v          = (v ^ (v >> 16)) * 0x7feb352du;
    v          = (v ^ (v >> 15)) * 0x846ca68bu;
    return float((v ^ (v >> 16)) >> 8) / 8388608.f - 1.f;
}
float smooth(float x) {
    return x * x * (3 - 2 * x);
}
float noise(float x, float z, unsigned seed) {
    const int i = int(std::floor(x)), j = int(std::floor(z));
    const float u = smooth(x - i), v = smooth(z - j);
    auto row = [&](int y) { return std::lerp(lattice(i, y, seed), lattice(i + 1, y, seed), u); };
    return std::lerp(row(j), row(j + 1), v);
}
void erode(Grid& heights) {
    // Thermal erosion transfers soil above the talus slope to the lowest neighbor.
    // Accumulate changes in a second grid to keep traversal order out of the slope test.
    Grid delta{};
    for (int z = 0; z < side; ++z)
        for (int x = 0; x < side; ++x) {
            const int i   = index(x, z);
            int low       = i;
            auto consider = [&](int j) {
                if (heights[j] < heights[low]) low = j;
            };
            if (x) consider(i - 1);
            if (z) consider(i - side);
            if (x < cells) consider(i + 1);
            if (z < cells) consider(i + side);
            const float transfer = .2f * std::max(0.f, heights[i] - heights[low] - .18f);
            delta[i] -= transfer;
            delta[low] += transfer;
        }
    for (int i = 0; i < samples; ++i)
        heights[i] += delta[i];
}
}  // namespace

bool valid(const Settings& s) {
    return s.seed >= min_settings.seed && s.seed <= max_settings.seed &&
           s.relief >= min_settings.relief && s.relief <= max_settings.relief &&
           s.frequency >= min_settings.frequency && s.frequency <= max_settings.frequency &&
           s.erosion >= min_settings.erosion && s.erosion <= max_settings.erosion;
}
void Heightmap::generate(Settings s) {
    if (!valid(s)) throw std::invalid_argument("invalid terrain settings");
    settings_ = s;
    for (int z = 0; z < side; ++z)
        for (int x = 0; x < side; ++x) {
            const float u = coordinate(x), v = coordinate(z);
            const float coastNoise = noise(u * .12f, v * .12f, s.seed + 11);
            const float coast      = smooth(std::clamp(
                (std::hypot(u, v) / extent + .13f * coastNoise - .43f) / .57f, 0.f, 1.f));
            float amplitude = .73f, frequency = s.frequency, sum = 0;
            for (int octave = 0; octave < 5; ++octave) {
                sum += amplitude * noise(u * frequency, v * frequency, s.seed + octave);
                amplitude *= .48f;
                frequency *= 2;
            }
            base_[index(x, z)] = 2.25f + s.relief * (sum + .18f) * (1 - .7f * coast) - 6.5f * coast;
        }
    for (int i = 0; i < s.erosion; ++i)
        erode(base_);
}
bool Heightmap::set_edits(const Grid& edits) {
    for (auto h : edits)
        if (!(std::abs(h) <= max_offset)) return false;
    edits_ = edits;
    return true;
}
bool Heightmap::sculpt(float x, float z, float radius, float amount) {
    if (!(radius > 0) || !std::isfinite(radius) || !std::isfinite(amount) || !std::isfinite(x) ||
        !std::isfinite(z))
        return false;
    bool changed = false;
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            const float dx = coordinate(i) - x, dz = coordinate(j) - z;
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d >= radius) continue;
            auto& h = edits_[index(i, j)];
            const float next =
                std::clamp(h + amount * smooth(1 - d / radius), -max_offset, max_offset);
            changed |= next != h;
            h = next;
        }
    return changed;
}
Vec3 Heightmap::vertex(int x, int z) const {
    if (x < 0 || z < 0 || x >= side || z >= side) throw std::out_of_range("invalid terrain vertex");
    const auto i = index(x, z);
    return {coordinate(x), base_.at(i) + edits_.at(i), coordinate(z)};
}
float Heightmap::height(float x, float z) const {
    if (!std::isfinite(x) || !std::isfinite(z))
        throw std::invalid_argument("invalid terrain sample");
    const float u = std::clamp((x + extent) / spacing, 0.f, float(cells));
    const float v = std::clamp((z + extent) / spacing, 0.f, float(cells));
    const int i = std::min(int(u), cells - 1), j = std::min(int(v), cells - 1);
    const float a = u - i, b = v - j;
    const float h00 = vertex(i, j).y, h01 = vertex(i, j + 1).y, h10 = vertex(i + 1, j).y,
                h11 = vertex(i + 1, j + 1).y;
    if (a + b <= 1) return h00 + (h10 - h00) * a + (h01 - h00) * b;
    return h11 + (h01 - h11) * (1 - a) + (h10 - h11) * (1 - b);
}

std::optional<Vec3> Heightmap::intersect(Vec3 origin, Vec3 direction) const {
    if (!is_finite(origin) || !is_finite(direction)) return {};
    float nearest = std::numeric_limits<float>::infinity();
    // Solve ray vs. the affine height function on each triangle. Opposite corners
    // use negative steps so both triangles share the same barycentric test.
    auto triangle = [&](Vec3 corner, float dx, float dz, float step) {
        const float u = (origin.x - corner.x) / step, v = (origin.z - corner.z) / step;
        const float du = direction.x / step, dv = direction.z / step;
        const float denominator = direction.y - dx * du - dz * dv;
        if (std::abs(denominator) < 1e-7f) return;
        const float t = (corner.y + dx * u + dz * v - origin.y) / denominator;
        if (!(t >= 0 && t < nearest)) return;
        const float a = u + du * t, b = v + dv * t;
        if (a >= -1.e-5f && b >= -1.e-5f && a + b <= 1.00001f) nearest = t;
    };
    for (int z = 0; z < cells; ++z)
        for (int x = 0; x < cells; ++x) {
            const Vec3 a = vertex(x, z), d = vertex(x + 1, z + 1);
            const float b = vertex(x + 1, z).y, c = vertex(x, z + 1).y;
            triangle(a, b - a.y, c - a.y, spacing);
            triangle(d, c - d.y, b - d.y, -spacing);
        }
    if (!std::isfinite(nearest)) return {};
    return origin + direction * nearest;
}
}  // namespace engine::terrain
