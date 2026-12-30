#pragma once
#include <map>
#include <span>

#include "engine/physics.h"
#include "engine/surface.h"

namespace engine::planet {
// The physics of one hex, with solid ground near whatever needs it. A server keeps one
// per occupied hex and a client one for its own. The surface must outlive this.
class Region {
public:
    Region(const Surface& surface, const Patch& patch, unsigned tick_rate = 60);
    // Load ground around these local points and drop it where none remain. Call before
    // creating or stepping anything that moves, with a point near each.
    void support(std::span<const Vec3> points, double meters = 60);
    bool needs_update() const { return revision_ != surface_.revision(); }
    std::size_t tiles() const { return ground_.size(); }

    const Patch& patch() const { return patch_; }
    physics::World& world() { return world_; }

private:
    static constexpr int tile_detail   = 4;
    static constexpr double tile_width = finest_spacing * (1 << tile_detail);
    const Surface& surface_;
    Patch patch_;
    int level_;
    physics::World world_;
    std::map<Tile, physics::Piece> ground_;
    std::map<std::size_t, physics::Body> blocks_;
    std::map<std::size_t, physics::Body> roofs_;
    std::uint64_t revision_ = 0;
    physics::Body body_;
};
}  // namespace engine::planet
