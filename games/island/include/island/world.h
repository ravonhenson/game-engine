#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "engine/terrain.h"

namespace island {
using engine::Vec3;
enum class Kind { spawn, timber, stone };
struct Site {
    static constexpr float min_radius = .5f, max_radius = 4.f, placement_radius = 1.6f;
    static constexpr int min_amount = 1, max_amount = 32;

    unsigned id;
    Kind kind;
    float x, z, radius;
    int amount;
    bool operator==(const Site&) const = default;
};

// Readers can retain an entire tick. The map changes only on edits, and its
// heightmap is shared across edits to water or sites.
struct Map {
    std::uint64_t revision, terrain_revision;
    std::shared_ptr<const engine::terrain::Heightmap> terrain;
    float water;
    std::vector<Site> sites;
    Vec3 ground(float x, float z) const { return {x, terrain->height(x, z), z}; }
};
struct Snapshot {
    std::uint64_t tick;
    std::shared_ptr<const Map> map;
    std::optional<Vec3> courier;
};
using PublishedSnapshot = std::shared_ptr<const Snapshot>;

// Authored changes and runtime ticks are independent. The application owns pacing.
class World {
public:
    static constexpr unsigned tick_rate = 60;
    static constexpr unsigned max_sites = 64;
    static constexpr float min_water = -2.f, max_water = 4.f;

    World();
    const engine::terrain::Heightmap& terrain() const { return terrain_; }
    float water() const { return water_; }
    const std::vector<Site>& sites() const { return sites_; }
    const Site* find(unsigned id) const;
    Vec3 ground(float x, float z) const { return {x, terrain_.height(x, z), z}; }
    Vec3 center(const Site& site) const { return ground(site.x, site.z); }

    // Returns false on invalid or unchanged input. A rejected edit has no side effects.
    bool generate(engine::terrain::Settings settings);
    bool sculpt(float x, float z, float radius, float amount);
    bool set_water(float water);
    [[nodiscard]] std::optional<unsigned> place(Kind kind, float x, float z);
    bool update(const Site& site);
    bool remove(unsigned id);
    // Replace all authored data together and start a new session at tick zero.
    bool replace(engine::terrain::Heightmap terrain, float water, std::vector<Site> sites);

    std::uint64_t revision() const { return revision_; }
    std::uint64_t terrain_revision() const { return terrain_revision_; }
    std::span<const Vec3> route() const { return route_; }
    void step() { ++tick_; }
    std::uint64_t tick() const { return tick_; }
    std::optional<Vec3> courier() const;
    [[nodiscard]] PublishedSnapshot snapshot() const;

private:
    engine::terrain::Heightmap terrain_;
    float water_{};
    std::vector<Site> sites_;
    std::vector<Vec3> route_;
    mutable PublishedSnapshot published_;
    std::uint64_t tick_{}, revision_ = 1, terrain_revision_ = 1;

    void terrain_changed();
    std::vector<Vec3> find_route() const;
};
}  // namespace island
