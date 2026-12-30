#pragma once
#include <map>

#include "engine/forest.h"
#include "ribbon.h"

namespace engine::planet {
// Up to 16 neighboring terrain tiles of one level of detail. Higher keys hold
// rivers and forest batches. Vertices use the planet's axes, relative to the anchor. Normals carry
// temperature, rain and height above the nearest shore, and UVs the slope. Water
// uses water_mark instead. Rivers add their width in meters to that mark and
// store their position across the channel (-1 to 1) in the other coordinate.
struct GroundPatch {
    using Key = std::pair<int, Tile>;  // Level of detail and the tile that holds them all
    static constexpr int forest       = Tile::max_level + 3;
    static constexpr float water_mark = 1000;
    Key key{};
    Point anchor;
    float tree_bound = 0;  // Radius of a forest batch, including crowns
    std::vector<SurfaceVertex> vertices;
    std::vector<std::uint32_t> indices;  // Empty when no longer in view
};

// Covers the planet with tiles that shrink toward the viewer, so each triangle spans a
// similar angle. Tiles are kept while they stay in use.
class GroundBuilder {
public:
    explicit GroundBuilder(const Surface& surface);
    // Only what changed since the last call. It must all be shown at once.
    // Clearance is the height of the eye above the ground below it.
    std::vector<GroundPatch> build(Point eye, double clearance);
    void invalidate();
    // How far away anything can be seen.
    double range(Point eye) const;

private:
    static constexpr int detail = 4, river_level = Tile::max_level + 1;
    struct Piece {
        Point origin;
        std::vector<SurfaceVertex> vertices;
        std::vector<std::uint32_t> indices;
        int unused = 0;
    };
    Piece make(Tile tile) const;
    using Choice = std::map<GroundPatch::Key, std::vector<Tile>>;
    Choice choose(Point eye, double clearance) const;
    // Rivers between two distances in meters.
    std::vector<GroundPatch> rivers(Point eye, double clearance, int index, double from,
                                    double to) const;

    struct Stand {
        int detail = -1;
        std::vector<Tree> trees;
    };
    std::map<Tile, Stand> stands_;
    std::vector<GroundPatch> removed_;
    void forest(Point eye, double clearance, std::vector<GroundPatch>& changed);

    const Planet& planet_;
    const Grid& grid_;
    const Surface& surface_;

    double peak_;
    int coarsest_, finest_;
    std::map<Tile, Piece> pieces_;
    Choice shown_;
    struct Built {
        Point eye{};
        double clearance    = 1e18;
        bool above          = false;  // Beyond the range of visible rivers
        std::size_t patches = 0;
    };
    std::array<Built, 2> rivers_from_;  // For near and far rivers
};
}  // namespace engine::planet
