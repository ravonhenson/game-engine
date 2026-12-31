#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "engine/math.h"

namespace engine {
// Probe centers are origin + spacing * integer coordinates. The outer cells
// extend half a spacing beyond the first and last center on each axis.
struct ProbeGrid {
    Vec3 origin{};
    float spacing = 1;
    std::array<uint32_t, 3> counts{2, 2, 2};

    bool operator==(const ProbeGrid&) const = default;
    uint32_t size() const;              // Checked before allocation.
    Vec3 center(uint32_t index) const;  // X changes fastest, then Y, then Z.
};

// Scene-linear irradiance divided by pi, before the receiving material.
// Separate first-hit emitters so future area lights can replace that term.
struct ProbeLight {
    alignas(16) Vec3 sky{};
    alignas(16) Vec3 bounce{};
    alignas(16) Vec3 emitters{};
    Vec3 total() const { return sky + bounce + emitters; }
};
struct ProbeDistance {
    float mean{}, square{};  // E[d], E[d*d] in world units and world units squared.
};
struct Probe {
    static constexpr uint32_t light_side = 6, distance_side = 12;
    std::array<ProbeLight, light_side * light_side> light{};
    std::array<ProbeDistance, distance_side * distance_side> distance{};
};
struct ProbeLookup {
    ProbeLight light{};
    bool covered{};  // True even when all eight neighbors are blocked. In that case light is black.
    float weight{};
};

// Immutable snapshot. Sharing one across frames also reuses its GPU upload.
class ProbeVolume {
public:
    ProbeVolume(ProbeGrid grid, std::vector<Probe> data);
    const ProbeGrid& grid() const { return grid_; }
    std::span<const Probe> data() const { return data_; }
    ProbeLookup lookup(Vec3 position, Vec3 normal, Vec3 geometric_normal) const;

    // Center of a texel in the square octahedral direction map.
    static Vec3 direction(uint32_t texel, uint32_t side);

private:
    const ProbeGrid grid_;
    const std::vector<Probe> data_;
};
}  // namespace engine
