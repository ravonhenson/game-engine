#pragma once

#include <compare>
#include <map>

#include "engine/math.h"
#include "engine/planet.h"
#include "engine/transform.h"

// Positions, ground and local spaces on a generated planet. Planet positions are
// doubles in meters from its center. Physics and rendering use small local floats.
namespace engine::planet {
using Point = Direction;  // Meters from the planet's center, not unit length

// Grid level of the hexes that share one local space, 1.7 km apart at a 100 km radius.
inline constexpr int hex_level = 6;

// The rotation from the planet's axes to a space with these ones. All are unit length, at
// right angles and right-handed.
Quaternion rotation_to(Direction x, Direction y, Direction z);
// The rotation of a model, with +Y up and -Z ahead, that stands on the planet facing forward.
Quaternion standing(Direction up, Direction forward);

// A right-handed space fixed to one hex for the life of the world. The origin is at
// sea level in the middle of the hex, where +Y is up. Away from it the ground curves.
struct Patch {
    std::int32_t hex = -1;
    double radius{};
    Direction x, y, z;

    Vec3 local(Point point) const;
    Point planet(Vec3 local) const;
    // Directions and velocities turn without moving.
    Vec3 turn_local(Direction v) const;
    Direction turn_planet(Vec3 v) const;
    Quaternion rotation() const { return conjugate(rotation_to(x, y, z)); }  // Local to planet
    Vec3 center() const { return {0, float(-radius), 0}; }
    Vec3 up(Vec3 local) const;
};

// The hexes of one planet. Everyone in the same hex shares the same patch.
class Hexes {
public:
    explicit Hexes(double radius) : radius_(radius), grid_(hex_level) {}
    Patch patch(std::int32_t hex) const;
    std::int32_t at(Point point, std::int32_t near = 0) const;
    // Stay in the current hex until well past its border, so pacing along one
    // does not switch back and forth.
    std::int32_t follow(Point point, std::int32_t current, double margin = 10) const;
    const Grid& grid() const { return grid_; }

private:
    double radius_;
    Grid grid_;
};

// Remove the vertical part of a heading, keeping its length. Repeating this while
// moving follows a straight line and works the same at the poles as anywhere else.
Direction level(Direction heading, Direction up);

// One triangle of the planet, from 20 faces at level 0 down to tiles of a few meters.
// Each level splits a tile in four. Children 0 to 2 keep a corner and 3 is the middle.
struct Tile {
    static constexpr int max_level = 24;
    std::uint64_t path{};  // Two bits per level, the last split lowest
    std::uint8_t face{}, level{};
    auto operator<=>(const Tile&) const = default;
    Tile child(int i) const { return {path << 2 | unsigned(i), face, std::uint8_t(level + 1)}; }
};
std::array<Direction, 3> corners(Tile tile);
Tile tile_at(Direction direction, int level);
// Every tile that may lie within a distance of a direction, in a fixed order.
std::vector<Tile> tiles_near(Direction direction, double meters, double radius, int level);
// The first level whose tiles are at most this wide.
int tile_level(double radius, double meters);

// A tile split 2^detail times along each edge. Tiles sharing an edge share its points.
struct Lattice {
    std::vector<Direction> points;
    std::vector<std::uint32_t> indices;  // Counterclockwise from above
    std::vector<std::uint32_t> border;   // Once around, counterclockwise
};
Lattice lattice(Tile tile, int detail);

// Triangles relative to a nearby origin. Tiles sharing an edge share its vertices.
struct TileMesh {
    Vec3 origin;  // In the patch
    std::vector<Vec3> vertices;
    std::vector<std::uint32_t> indices;
};

// Raise when the shape below changes. Saved worlds depend on it like the generator.
inline constexpr std::uint32_t surface_version = 1;
// Spacing in meters of the finest ground, shared by physics and nearby rendering.
inline constexpr double finest_spacing = 2;

// One bend of a river, from the middle of one side of a cell to another. Points are on the
// grid, before Surface::from_grid turns them into places.
struct Stream {
    static constexpr int pieces = 8;
    std::int32_t cell;
    std::array<Direction, pieces + 1> points;
    std::array<double, pieces + 1> levels, widths;  // Of the water, in meters
};

// The ground, including saved foundations. Between the planet's cells it rounds off
// their slopes, carves rivers and adds ridges, gullies, hills and dunes to suit the place.
// The grid itself is bent, so that no coast or river shows its hexagons. Caves are separate
// volumes, so this is not the only surface that can exist at a direction. Keeps references
// to both arguments.
class Surface {
public:
    Surface(const Planet& planet, const Grid& grid);
    // Where a place falls on the grid, and the place where a point of the grid lies.
    Direction to_grid(Direction place) const;
    Direction from_grid(Direction point, double within = .001) const;  // In meters
    // The three cells around a point of the grid and their shares, which total one.
    struct Blend {
        std::array<std::int32_t, 3> cells;
        std::array<double, 3> shares;
    };
    Blend blend(Direction point, std::int32_t& cell) const;
    static constexpr double dry = -1e9;  // The level of water that is not there
    // Everything about one spot. Shore is the height above the nearest water, negative
    // under seas and lakes and large far inland. Still is the level of the sea or lake
    // nearby, which covers the spot where natural, the height before rivers, is lower.
    struct Ground {
        double height, shore, temperature, rain, natural, still = dry, river = dry;
        double shelter           = 0;  // Fraction of daylight blocked by surrounding rock
        bool excavated           = false;
        std::uint64_t foundation = 0;  // Includes the transition
    };
    // Shapes too small to show at a spacing in meters are left out. Physics and nearby
    // rendering use zero, which keeps them all.
    Ground sample(Direction place, std::int32_t& cell, double spacing = 0) const;
    // Meters of water over the ground, negative by the height above nearby water.
    // Far below zero where there is none.
    double depth(Direction place, std::int32_t& cell) const;
    // Meters of water above a world point, zero outside the water column.
    double submersion(Point point, std::int32_t& cell) const;
    // Meters above sea level. The cell is a starting guess, updated for the next call.
    double height(Direction place, std::int32_t& cell) const;
    // The outer surface includes roofs. Height and sample follow the excavated floor.
    double exterior(Direction place, std::int32_t& cell) const;
    Point ground(Direction place) const;
    Planet with_cave(Direction center, Direction forward) const;
    Edits dig(Direction center, Direction forward) const;
    Edits level_pad(Direction center, double meters) const;
    struct Change {
        Direction center;
        double reach;
    };
    // Apply between simulation steps with readers stopped. Use Landscape::apply when rendering.
    void apply(Planet& owner, Edits edits);
    std::uint64_t revision() const { return revision_; }
    const std::vector<Change>& changes() const { return changes_; }
    struct Nearby {
        std::vector<std::size_t> blocks, roofs;
    };
    Nearby nearby(Point position, double meters) const;
    struct Roof {
        static constexpr int columns = 17;
        Point origin;
        Direction forward;
        std::vector<Direction> offsets;
        std::vector<std::uint32_t> indices;
    };
    const std::vector<Roof>& roofs() const { return roofs_; }
    // Returns an edited copy so active terrain workers can keep reading the original.
    Planet with_foundation(Direction center, double meters) const;
    TileMesh mesh(Tile tile, int detail, const Patch& patch) const;
    double radius() const { return planet_.settings.radius; }
    const Planet& planet() const { return planet_; }
    const Grid& grid() const { return grid_; }
    struct Block {
        Point center;
        Quaternion rotation;
        Vec3 size, tint;
        float bound;
    };
    const std::vector<Block>& blocks() const { return blocks_; }
    bool wet(std::int32_t cell) const;
    float shore(std::int32_t cell) const { return cells_[cell].shore; }
    const std::vector<Stream>& streams() const { return streams_; }

private:
    struct Cell {
        Vec3 slope;  // Uphill, in meters per meter
        float shore;
        std::int32_t streams;  // Where its part of nearby_ begins
    };
    // The closest river. Edge is the distance from its water, negative inside.
    struct Channel {
        double edge = 1e9, width = 0, level = 0;
    };
    void find_streams();
    Channel channel(Direction point, std::int32_t cell) const;
    void carve(Ground& ground, const Channel& channel, Direction vary, double spacing) const;
    double detail(Direction direction, Direction slope, const Ground& base, double spacing) const;
    using Bin = std::array<int, 3>;
    static Bin bin(Point point);
    struct Bucket {
        std::vector<std::size_t> pads, caves, blocks, roofs;
    };
    std::map<Bin, Bucket> index_;
    void index_edits(const Edits& edits);
    std::uint64_t revision_ = 0;
    std::vector<Change> changes_;
    std::vector<Roof> roofs_;
    std::vector<Block> blocks_;
    std::vector<Cell> cells_;  // With an extra one that ends the last list of streams
    std::vector<Stream> streams_;
    std::vector<std::int32_t> nearby_;  // Streams in or beside each cell
    double cell_width_;
    const Planet& planet_;
    const Grid& grid_;
};
}  // namespace engine::planet
