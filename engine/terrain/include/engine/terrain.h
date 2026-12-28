#pragma once

#include <array>
#include <optional>

#include "engine/math.h"

namespace engine::terrain {
// A centered 48 m tile with one height every half meter. Rows run toward +Z.
inline constexpr int cells = 96, side = cells + 1, samples = side * side;
inline constexpr float spacing = .5f, extent = cells * spacing * .5f;
inline constexpr float max_offset = 8.f;
using Grid                        = std::array<float, samples>;
struct Settings {
    int seed     = 37;
    float relief = 4.2f, frequency = .09f;
    int erosion                            = 8;
    bool operator==(const Settings&) const = default;
};
inline constexpr Settings min_settings{0, 0.f, .025f, 0};
inline constexpr Settings max_settings{9999, 9.f, .25f, 40};
bool valid(const Settings& settings);
constexpr int index(int x, int z) {
    return z * side + x;
}
constexpr float coordinate(int n) {
    return n * spacing - extent;
}

// The base surface and the hand-authored offsets have separate lifetimes.
class Heightmap {
public:
    explicit Heightmap(Settings settings = {}) { generate(settings); }
    void generate(Settings settings);
    Settings settings() const { return settings_; }
    const Grid& edits() const { return edits_; }
    // Reject the entire grid if any offset is invalid.
    [[nodiscard]] bool set_edits(const Grid& edits);
    bool sculpt(float x, float z, float radius, float amount);
    Vec3 vertex(int x, int z) const;
    float height(float x, float z) const;
    // Match the two rendered triangles in each cell, including their shared diagonal.
    std::optional<Vec3> intersect(Vec3 origin, Vec3 direction) const;

private:
    Settings settings_;
    Grid base_{}, edits_{};
};
}  // namespace engine::terrain
