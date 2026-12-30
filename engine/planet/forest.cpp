#include "engine/forest.h"

#include <stdexcept>

#include "detail.h"

namespace engine::planet {
int tree_level(const Surface& surface) {
    return tile_level(surface.radius(), 16);
}

std::vector<Tree> trees(const Surface& surface, Tile tile) {
    const int level = tree_level(surface);
    if (tile.level > level || level - tile.level > 4)
        throw std::invalid_argument("expected a local forest tile");

    const auto& planet = surface.planet();
    const auto seed    = planet.settings.seed;
    std::vector<Tree> result;
    std::int32_t cell = 0;
    auto plant        = [&](Tile site) {
        const auto key = detail::scramble(seed ^ (std::uint64_t(site.face) << 56) ^ site.path);
        auto roll = [&](unsigned n) { return double(detail::scramble(key + n) >> 11) * 0x1p-53; };
        const auto [a, b, c] = corners(site);
        // Keep some distance from every edge, including edges owned by another hex.
        double u = roll(1), v = roll(2);
        if (u + v > 1) u = 1 - u, v = 1 - v;
        const auto up =
            normalize(a * (.16 + .52 * (1 - u - v)) + b * (.16 + .52 * u) + c * (.16 + .52 * v));
        cell = surface.grid().nearest(surface.to_grid(up), cell);
        TreeKind kind;
        double density, height;
        switch (planet.biome[cell]) {
            case Biome::boreal:
                kind    = TreeKind::pine;
                density = .61;
                height  = 14;
                break;
            case Biome::forest:
                kind    = TreeKind::broadleaf;
                density = .67;
                height  = 12;
                break;
            case Biome::rainforest:
                kind    = TreeKind::tropical;
                density = .82;
                height  = 18;
                break;
            case Biome::savanna:
                kind    = TreeKind::acacia;
                density = .085;
                height  = 8;
                break;
            case Biome::grassland:
                kind    = TreeKind::broadleaf;
                density = .045;
                height  = 9;
                break;
            default: return;
        }
        // Distinct stands and clearings. Compensate for the area of a site on
        // planets where the next power of two makes the grid much finer.
        const double radius = surface.radius();
        const double area   = .5 * length(cross(b - a, c - a)) * radius * radius;
        const double stand  = detail::noise(up * (radius / 95.), seed + 91);
        if (roll(3) >= density * (area / 75.) * std::clamp(.88 + stand * 2.6, 0., 1.6)) return;
        const auto ground = surface.sample(up, cell);
        if (ground.excavated || ground.foundation || ground.shore < 3 ||
            ground.height < ground.still + 1 || ground.height < ground.river + 1 ||
            ground.temperature < -1 || ground.height > 1400)
            return;
        const auto east  = normalize((b - a) - up * dot(b - a, up)),
                   north = normalize(cross(up, east));
        auto slope       = [&](Direction d) {
            return (surface.height(normalize(up + d * (2. / radius)), cell) - ground.height) * .5;
        };
        const double x = slope(east), z = slope(north);
        if (x * x + z * z > .36) return;
        height *= .7 + .6 * roll(4);
        result.push_back({site, up * (radius + ground.height), kind, height,
                          height * (.016 + .011 * roll(5)), std::uint32_t(key)});
    };
    auto visit = [&](auto& self, Tile at) -> void {
        if (at.level == level) return plant(at);
        for (int i = 0; i < 4; ++i)
            self(self, at.child(i));
    };
    visit(visit, tile);
    return result;
}
}  // namespace engine::planet
