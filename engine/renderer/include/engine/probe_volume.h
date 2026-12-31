#pragma once

#include <array>
#include <cstdint>
#include <optional>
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

    // A fixed grid has one level. Scrolling levels double their cell size and
    // share a world-space lattice, including when zoom changes the base spacing.
    static constexpr uint32_t max_levels = 6;
    uint32_t levels                      = 1;
    // Centers snap to cells. The blend follows the unsnapped focus to avoid
    // popping a whole band of illumination at each lattice step.
    std::optional<Vec3> focus{};
    bool scrolling() const { return levels > 1 || focus.has_value(); }
    static ProbeGrid around(Vec3 focus, float spacing, std::array<uint32_t, 3> counts,
                            uint32_t levels);
    ProbeGrid level(uint32_t index) const;
    // Absolute integer indices of the first center in a snapped level.
    // The scrolling extent check guarantees exact representation in float.
    Vec3 first_cell() const;
    // Signed inset of the trilinear footprint at a scroll boundary, in cells.
    Vec3 border_shift() const;
    uint32_t cells_per_level() const { return counts[0] * counts[1] * counts[2]; }
    float spacing_at(uint32_t index) const;

    bool operator==(const ProbeGrid&) const = default;
    uint32_t size() const;              // Checked before allocation.
    Vec3 center(uint32_t index) const;  // X changes fastest, then Y, then Z.
};

// Convert a cell in the new grid to its exact predecessor. Negative bases
// denote missing levels. Never wrap out-of-range coordinates to another row.
struct ProbeShift {
    std::array<int32_t, 3> delta{};
    int32_t base = -1;
};
struct ProbeOverlap {
    std::array<ProbeShift, ProbeGrid::max_levels> shifts{};
    uint32_t retained{};
    static ProbeOverlap between(const ProbeGrid& current, const ProbeGrid& previous);
    uint32_t previous_index(const ProbeGrid& current, uint32_t index) const;
};

// Scene-linear irradiance divided by pi, before the receiving material.
// Separate first-hit emitters so future area lights can replace that term.
struct ProbeLight {
    alignas(16) Vec3 sky{};
    alignas(16) Vec3 bounce{};
    alignas(16) Vec3 emitters{};
    // First-hit blocked fraction in a directional cosine^4 lobe. The final
    // word of the existing texel is free. Hand-authored volumes default open.
    float sky_occlusion{};
    Vec3 total() const { return sky + bounce + emitters; }
};
struct ProbeDistance {
    float mean{}, square{};  // E[d], E[d*d] in world units and world units squared.
};
// Cell-relative displacement. Keep the interpolation lattice fixed, but measure
// visibility and receiver facing from the actual sample position.
enum class ProbeState : uint32_t { valid, relocated, inactive };
struct alignas(16) ProbePlacement {
    static constexpr float max_offset = .45f;
    Vec3 offset{};
    ProbeState state{};
    bool operator==(const ProbePlacement&) const = default;
    bool well_formed() const;
};
struct ProbeCounts {
    uint32_t valid{}, relocated{}, inactive{};
    bool operator==(const ProbeCounts&) const = default;
};
// Independent effective sample counts let light-only edits keep the more
// stable distance moments. The maximum corresponds to a 97% history weight.
struct alignas(16) ProbeHistoryLength {
    static constexpr float history_weight  = .97f;
    static constexpr float limit           = 1.f / (1.f - history_weight);
    static constexpr float recovery_frames = 8;
    // First-hit sky and emission can stay stable while a local light moves.
    float light = limit, distance = limit, recovery = 0, sources = limit;
};
// Local changes use world-space bounds. Lighting changes leave visibility
// history alone. Hard edits discard stale feedback.
struct ProbeChange {
    // direct_light clears reflected light only. lighting can also invalidate
    // first-hit sky or emitter radiance.
    enum class Kind { moving_light, moving_geometry, shading, lighting, geometry, direct_light };
    Vec3 low{}, high{};
    Kind kind = Kind::geometry;
    // Fraction of this kind's maximum incoming weight, in [0,1]. For pure
    // motion use strength 0 and specify the world distance since the last
    // accepted submission. Each grid level then sets its own response.
    float strength = 1, displacement = 0;
};
class ProbeChanges {
public:
    static constexpr uint32_t capacity = 16;
    static constexpr float light_cells = .5f, distance_cells = .25f;
    struct Region {
        Vec3 low;
        float light;
        Vec3 high;
        float distance;
        float sources, travel, geometry, span;  // Lamp travel, blocker travel and longest side.
    };
    bool adaptive{};
    void include(const ProbeChange& change);
    void everywhere(ProbeChange::Kind kind, float strength = 1);
    // Sun and unbounded lamps only change reflected light. First-hit sky
    // and emission stay independent of their movement.
    void illumination(ProbeChange::Kind kind, float strength, float travel = 0);
    float global_travel() const { return travel_; }
    std::span<const Region> regions() const { return {regions_.data(), count_}; }
    ProbeHistoryLength global() const { return global_; }
    ProbeHistoryLength limits(Vec3 center, float spacing) const;

private:
    ProbeHistoryLength global_{};
    float travel_{};
    std::array<Region, capacity> regions_{};
    uint32_t count_{};
};

struct Probe {
    static constexpr uint32_t light_side = 6, distance_side = 12;
    std::array<ProbeLight, light_side * light_side> light{};
    std::array<ProbeDistance, distance_side * distance_side> distance{};
    ProbePlacement placement{};
    ProbeHistoryLength samples{};
};
struct ProbeLookup {
    ProbeLight light{};
    bool covered{};  // True even when all eight neighbors are blocked. In that case light is black.
    float weight{};
};

// When sampling a previous volume after a scroll, interpolate on the current
// lattice and skip newly exposed corners before reading any prior data.
struct ProbeReprojection {
    ProbeReprojection(const ProbeGrid& current, const ProbeGrid& prior)
        : grid(current), previous(prior), overlap(ProbeOverlap::between(current, prior)) {}
    const ProbeGrid grid, previous;
    const ProbeOverlap overlap;
};

// Immutable snapshot. Sharing one across frames also reuses its GPU upload.
class ProbeVolume {
public:
    ProbeVolume(ProbeGrid grid, std::vector<Probe> data);
    const ProbeGrid& grid() const { return grid_; }
    std::span<const Probe> data() const { return data_; }
    ProbeCounts counts() const { return counts_; }
    // When sampling history, exclude any corner whose location changed.
    ProbeLookup lookup(Vec3 position, Vec3 normal, Vec3 geometric_normal,
                       std::span<const ProbePlacement> current = {},
                       const ProbeReprojection* reprojection   = nullptr) const;

    // Form the hit position only after subtracting the level origin. This
    // preserves sub-cell precision for feedback far from world zero.
    ProbeLookup lookup_relative(Vec3 origin, Vec3 delta, Vec3 normal, Vec3 geometric_normal,
                                std::span<const ProbePlacement> current = {},
                                const ProbeReprojection* reprojection   = nullptr) const;

    // Center of a texel in the square octahedral direction map.
    static Vec3 direction(uint32_t texel, uint32_t side);

private:
    const ProbeGrid grid_;
    const std::vector<Probe> data_;
    ProbeCounts counts_{};
};
}  // namespace engine
