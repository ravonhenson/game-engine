#include "engine/surface.h"

#include <algorithm>
#include <stdexcept>
#include <tuple>

#include "detail.h"
#include "vector.h"

namespace engine::planet {
namespace {
double volume(Direction a, Direction b, Direction c) {
    return dot(a, cross(b, c));
}
Direction middle(Direction a, Direction b) {
    return normalize(a + b);
}
using Corners = std::array<Direction, 3>;
// Land stands this far over the height of its cell, clear of any water beside it.
constexpr double land_rise = 3;
// Height of river banks over the water, and how far valleys reach in widths of a cell.
// Cells only know the rivers next to them, so valleys end short of half a width more.
constexpr double bank_height = 1.2, valley = .52;
Corners split(const Corners& t, int child) {
    const auto [a, b, c] = t;
    switch (child) {
        case 0: return {a, middle(a, b), middle(c, a)};
        case 1: return {b, middle(b, c), middle(a, b)};
        case 2: return {c, middle(c, a), middle(b, c)};
        default: return {middle(a, b), middle(b, c), middle(c, a)};
    }
}
void check_level(int level) {
    if (level < 0 || level > Tile::max_level)
        throw std::invalid_argument("invalid planet tile level");
}
}  // namespace

Vec3 Patch::turn_local(Direction v) const {
    return {float(dot(v, x)), float(dot(v, y)), float(dot(v, z))};
}
Direction Patch::turn_planet(Vec3 v) const {
    return x * v.x + y * v.y + z * v.z;
}
Quaternion rotation_to(Direction x, Direction y, Direction z) {
    const double m[3][3] = {{x.x, x.y, x.z}, {y.x, y.y, y.z}, {z.x, z.y, z.z}};
    const double q[4]    = {1 + m[0][0] - m[1][1] - m[2][2], 1 - m[0][0] + m[1][1] - m[2][2],
                            1 - m[0][0] - m[1][1] + m[2][2], 1 + m[0][0] + m[1][1] + m[2][2]};
    const int i          = int(std::max_element(q, q + 4) - q);
    const double s = std::sqrt(q[i]) / 2, k = 1 / (4 * s);
    double r[4];
    if (i == 3) {
        r[0] = (m[2][1] - m[1][2]) * k, r[1] = (m[0][2] - m[2][0]) * k;
        r[2] = (m[1][0] - m[0][1]) * k;
    } else {
        const int a = (i + 1) % 3, b = (i + 2) % 3;
        r[a] = (m[a][i] + m[i][a]) * k, r[b] = (m[b][i] + m[i][b]) * k;
        r[3] = (m[b][a] - m[a][b]) * k;
    }
    r[i] = s;
    return {float(r[0]), float(r[1]), float(r[2]), float(r[3])};
}
Quaternion standing(Direction up, Direction forward) {
    up              = normalize(up);
    const auto back = normalize(level(forward, up)) * -1;
    return conjugate(rotation_to(cross(up, back), up, back));
}

Vec3 Patch::local(Point point) const {
    return turn_local(point - y * radius);
}
Point Patch::planet(Vec3 local) const {
    return y * radius + turn_planet(local);
}
Vec3 Patch::up(Vec3 local) const {
    return turn_local(normalize(planet(local)));
}

Patch Hexes::patch(std::int32_t hex) const {
    const auto up = grid_.cells.at(hex);
    // Any fixed sideways direction works. Avoid one that nearly points up.
    const Direction side = std::abs(up.y) < .9 ? Direction{0, 1, 0} : Direction{1, 0, 0};
    const auto x         = normalize(cross(side, up));
    return {hex, radius_, x, up, cross(x, up)};
}
std::int32_t Hexes::at(Point point, std::int32_t near) const {
    return grid_.nearest(normalize(point), near);
}
std::int32_t Hexes::follow(Point point, std::int32_t current, double margin) const {
    const auto next = at(point, current);
    if (next == current) return current;
    // The border is the plane halfway between the two centers.
    const auto across = normalize(grid_.cells[next] - grid_.cells[current]);
    return dot(point, across) > margin ? next : current;
}

Direction level(Direction heading, Direction up) {
    const auto flat   = heading - up * dot(heading, up);
    const double size = length(flat);
    return size > 0 ? flat * (length(heading) / size) : Direction{};
}

std::array<Direction, 3> corners(Tile tile) {
    check_level(tile.level);
    auto t = base_faces().at(tile.face);
    for (int i = tile.level - 1; i >= 0; --i)
        t = split(t, int(tile.path >> 2 * i & 3));
    return t;
}
Tile tile_at(Direction d, int level) {
    check_level(level);
    Tile tile;
    double best      = -2;
    const auto& base = base_faces();
    for (std::size_t i = 0; i < base.size(); ++i) {
        const auto [a, b, c] = base[i];
        const double inside  = std::min({volume(a, b, d), volume(b, c, d), volume(c, a, d)});
        if (inside > best) best = inside, tile.face = std::uint8_t(i);
    }
    auto t = base[tile.face];
    while (tile.level < level) {
        const auto [ab, bc, ca] = split(t, 3);
        const int child         = volume(ca, ab, d) < 0   ? 0
                                  : volume(ab, bc, d) < 0 ? 1
                                  : volume(bc, ca, d) < 0 ? 2
                                                          : 3;
        t                       = split(t, child);
        tile                    = tile.child(child);
    }
    return tile;
}
std::vector<Tile> tiles_near(Direction d, double meters, double radius, int level) {
    check_level(level);
    std::vector<Tile> found;
    const double reach = meters / radius;
    auto visit         = [&](auto& self, Tile tile, const Corners& t) -> void {
        // A circle through the corners contains the whole triangle.
        const auto middle = normalize(t[0] + t[1] + t[2]);
        double size       = 0;
        for (auto c : t)
            size = std::max(size, length(c - middle));
        if (length(d - middle) > reach + size) return;
        if (tile.level == level) {
            found.push_back(tile);
            return;
        }
        for (int i = 0; i < 4; ++i)
            self(self, tile.child(i), split(t, i));
    };
    for (std::size_t i = 0; i < base_faces().size(); ++i)
        visit(visit, {0, std::uint8_t(i), 0}, base_faces()[i]);
    return found;
}
int tile_level(double radius, double meters) {
    // The widest edge at any level is under 1.3 radii, halved each time.
    int level = 0;
    for (double width = 1.3 * radius; width > meters && level < Tile::max_level; width /= 2)
        ++level;
    return level;
}

bool Surface::wet(std::int32_t cell) const {
    return planet_.sea(cell) || planet_.biome[cell] == Biome::lake;
}
namespace {
// A closed rock volume. The sides and rear extend into the banks of the excavation.
// Right cross forward points out of the planet.
Surface::Roof cave_roof(const Cave& c, double radius, std::uint64_t seed) {
    Surface::Roof rock;
    rock.origin           = c.center * (radius + c.elevation);
    const auto right      = cross(c.forward, c.center);
    const int rows        = int(c.length) + 7;
    rock.forward          = c.forward;
    constexpr int columns = Surface::Roof::columns;
    auto quad             = [&](unsigned a, unsigned b, unsigned d, unsigned e) {
        rock.indices.insert(rock.indices.end(), {a, b, d, a, d, e});
    };
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < columns; ++i) {
            const double x = i - 8, end = std::max(0., j - c.length);
            const auto offset  = right * x + c.forward * j;
            const double rough = detail::noise((rock.origin + offset) * .65, seed);
            const double bottom =
                std::max(-7.5, -1.45 - .23 * x * x - .42 * end * end + .65 * rough);
            const auto k = unsigned(rock.offsets.size()), row = 2u * columns;
            // Raise the rim above the banks. Keep the walking surface clear of coplanar faces.
            const double lip =
                detail::smooth((4. - j) / 4) * detail::smooth((8. - std::abs(x)) / 2.);
            const double rise = .035 + lip * std::clamp(.42 + .76 * rough, .08, .85);
            rock.offsets.push_back(offset + c.center * rise);
            rock.offsets.push_back(offset + c.center * bottom +
                                   c.forward * (j == 0 ? .85 * rough : 0));
            if (i && j) {
                quad(k - row - 2, k - row, k, k - 2);
                quad(k - row - 1, k - 1, k + 1, k - row + 1);
            }
            if (i && j == 0) quad(k - 1, k + 1, k, k - 2);
            if (i && j == rows - 1) quad(k - 2, k, k + 1, k - 1);
            if (j && i == 0) quad(k - row + 1, k - row, k, k + 1);
            if (j && i == columns - 1) quad(k - row, k - row + 1, k + 1, k);
        }
    return rock;
}
}  // namespace
Surface::Bin Surface::bin(Point p) {
    return {int(std::floor(p.x / 512)), int(std::floor(p.y / 512)), int(std::floor(p.z / 512))};
}

void Surface::index_edits(const Edits& edits) {
    if (!valid_edits(edits, radius())) throw std::invalid_argument("Invalid planet edits");
    std::map<Bin, Bucket> index;
    std::vector<Block> blocks;
    std::vector<Roof> roofs(edits.caves.size());
    // Register the footprint in every touched bin, including across face and hex boundaries.
    auto cover = [&](Direction center, double reach, auto insert) {
        const auto offset = Direction{reach, reach, reach};
        const auto lo = bin(center * radius() - offset), hi = bin(center * radius() + offset);
        for (int x = lo[0]; x <= hi[0]; ++x)
            for (int y = lo[1]; y <= hi[1]; ++y)
                for (int z = lo[2]; z <= hi[2]; ++z)
                    insert(index[{x, y, z}]);
    };
    for (std::size_t i = 0; i < edits.foundations.size(); ++i) {
        const auto& f = edits.foundations[i];
        cover(f.center, 1.5 * f.radius, [&](Bucket& bucket) { bucket.pads.push_back(i); });
    }
    for (std::size_t i = 0; i < edits.caves.size(); ++i) {
        const auto& c = edits.caves[i];
        cover(c.center, cave_reach, [&](Bucket& bucket) { bucket.caves.push_back(i); });
        index[bin(c.center * (radius() + c.elevation))].roofs.push_back(i);
        if (i >= roofs_.size() || c != planet_.caves[i])
            roofs[i] = cave_roof(c, radius(), planet_.settings.seed);
    }
    for (const auto& b : edits.blocks) {
        const auto& f =
            *std::find_if(edits.foundations.begin(), edits.foundations.end(),
                          [&](const Foundation& pad) { return pad.id == b.foundation; });
        const auto up   = f.center;
        const auto east = normalize(
            cross(std::abs(up.y) < .999999 ? Direction{0, 1, 0} : Direction{0, 0, 1}, up));
        const auto south = cross(east, up);
        const auto at    = up * (radius() + f.elevation + b.y) + east * b.x + south * b.z;
        const Vec3 size{float(b.width), float(b.height), float(b.depth)};
        blocks.push_back({at,
                          standing(up, south * -1),
                          size,
                          {float(b.red), float(b.green), float(b.blue)},
                          .5f * std::sqrt(engine::dot(size, size))});
    }

    for (std::size_t i = 0; i < blocks.size(); ++i)
        index[bin(blocks[i].center)].blocks.push_back(i);
    for (std::size_t i = 0; i < roofs.size(); ++i)
        if (roofs[i].offsets.empty()) roofs[i] = std::move(roofs_[i]);
    roofs_  = std::move(roofs);
    blocks_ = std::move(blocks);
    index_  = std::move(index);
}

Surface::Nearby Surface::nearby(Point position, double meters) const {
    Nearby out;
    if (index_.empty() || !(meters >= 0)) return out;
    // A part fits inside a 100 m pad and is at most 101 m tall.
    const double reach = std::min(meters, 1.e8) + 150;
    const auto delta   = Direction{reach, reach, reach};
    const auto lo = bin(position - delta), hi = bin(position + delta);
    for (auto it = index_.lower_bound(lo); it != index_.end() && it->first <= hi; ++it) {
        const auto& key = it->first;
        if (key[1] < lo[1] || key[1] > hi[1] || key[2] < lo[2] || key[2] > hi[2]) continue;
        for (auto i : it->second.blocks)
            if (length(blocks_[i].center - position) <= meters + blocks_[i].bound)
                out.blocks.push_back(i);
        for (auto i : it->second.roofs)
            if (length(roofs_[i].origin - position) <= meters + cave_reach) out.roofs.push_back(i);
    }
    return out;
}

void Surface::apply(Planet& owner, Edits edits) {
    if (&owner != &planet_) throw std::invalid_argument("Wrong planet for surface");
    std::vector<Change> changes;
    auto diff = [&](const Edits& before, const Edits& after) {
        for (const auto& f : before.foundations)
            if (std::find(after.foundations.begin(), after.foundations.end(), f) ==
                after.foundations.end())
                changes.push_back({f.center, f.radius * 1.5});
        for (const auto& c : before.caves)
            if (std::find(after.caves.begin(), after.caves.end(), c) == after.caves.end())
                changes.push_back({c.center, cave_reach});
    };
    diff(owner, edits);
    diff(edits, owner);
    index_edits(edits);
    static_cast<Edits&>(owner) = std::move(edits);
    changes_                   = std::move(changes);
    ++revision_;
}

Surface::Surface(const Planet& planet, const Grid& grid)
    : planet_(planet), grid_(grid), cells_(planet.height.size() + 1) {
    if (planet.height.size() != grid.cells.size())
        throw std::invalid_argument("planet and grid do not match");
    index_edits(planet);
    cell_width_ = length(grid.cells[0] - grid.cells[grid.neighbors[0][0]]) * radius();
    // Spread out from the water, so every cell knows how far and how high above it lies.
    std::vector<std::int32_t> order, source(grid.size(), -1), rings(grid.size());
    order.reserve(grid.size());
    for (std::int32_t i = 0; i < grid.size(); ++i)
        if (wet(i)) source[i] = i, order.push_back(i);
    for (std::size_t n = 0; n < order.size(); ++n)
        for (auto j : grid.neighbors[order[n]])
            if (j >= 0 && source[j] < 0)
                source[j] = source[order[n]], rings[j] = rings[order[n]] + 1, order.push_back(j);
    for (std::int32_t i = 0; i < grid.size(); ++i) {
        auto& cell = cells_[i];
        if (wet(i)) {
            cell.shore = planet.height[i] - planet.water[i];
            continue;
        }
        const double above =
            source[i] < 0 ? 1000
                          : planet.height[i] - planet.water[source[i]] + 10. * (rings[i] - 1);
        cell.shore = float(land_rise + std::clamp(above, 0., 1000.));
        // Beside water the ground only eases between cells, so it never dips below the
        // water where no water would be drawn.
        if (rings[i] == 1) continue;
        Direction slope{};
        for (auto j : grid.neighbors[i]) {
            if (j < 0) continue;
            const auto d = grid.cells[j] - grid.cells[i];
            slope        = slope + d * ((double(planet.height[j]) - planet.height[i]) /
                                 (3 * dot(d, d) * radius()));
        }
        cell.slope = {float(slope.x), float(slope.y), float(slope.z)};
    }
    find_streams();
}
void Surface::find_streams() {
    const auto& [p, grid] = std::tie(planet_, grid_);
    const auto n          = grid.size();
    auto carries          = [&](std::int32_t i) {
        return !p.sea(i) && p.flow[i] > river_flow && !(wet(i) && wet(p.downstream[i]));
    };
    // Water lies as high as its cell, a little under the land, and never climbs.
    std::vector<double> levels(n, dry);
    std::vector<std::int32_t> path;
    for (std::int32_t i = 0; i < n; ++i) {
        for (auto at = i; levels[at] == dry; at = p.downstream[at]) {
            path.push_back(at);
            if (wet(at)) break;
        }
        for (; !path.empty(); path.pop_back()) {
            const auto at = path.back();
            levels[at] =
                wet(at) ? p.water[at] : std::max<double>(p.height[at], levels[p.downstream[at]]);
        }
    }
    // Channels widen with the square root of their flow, in cubic meters per second.
    auto width = [&](std::int32_t i) {
        return std::min(7 * std::sqrt(p.flow[i] * 1e6 / 31'557'600), .2 * cell_width_);
    };
    // Where water leaves a cell. Rivers meet a sea or lake at its level.
    auto exit = [&](std::int32_t i) { return middle(grid.cells[i], grid.cells[p.downstream[i]]); };
    auto exit_level = [&](std::int32_t i) {
        const auto next = p.downstream[i];
        return wet(next) ? levels[next] : wet(i) ? levels[i] : (levels[i] + levels[next]) / 2;
    };
    auto add = [&](std::int32_t cell, const Corners& bend, std::array<double, 3> level, double from,
                   double to) {
        Stream s{.cell = cell};
        for (int i = 0; i <= Stream::pieces; ++i) {
            const double t = double(i) / Stream::pieces, a = (1 - t) * (1 - t), b = 2 * t * (1 - t),
                         c = t * t;
            s.points[i]    = normalize(bend[0] * a + bend[1] * b + bend[2] * c);
            s.levels[i]    = level[0] * a + level[1] * b + level[2] * c;
            s.widths[i]    = from + (to - from) * t;
        }
        streams_.push_back(s);
    };
    for (std::int32_t i = 0; i < n; ++i) {
        const auto here = grid.cells[i];
        bool spring     = true;
        for (auto j : grid.neighbors[i]) {
            if (j < 0 || p.downstream[j] != i || !carries(j)) continue;
            spring = false;
            if (wet(i))
                add(i, {exit(j), middle(exit(j), here), here}, {levels[i], levels[i], levels[i]},
                    width(j), width(j));
            else if (carries(i))
                add(i, {exit(j), here, exit(i)}, {exit_level(j), levels[i], exit_level(i)},
                    width(j), width(i));
        }
        if (carries(i) && (spring || wet(i)))
            add(i, {here, middle(here, exit(i)), exit(i)},
                {levels[i], (levels[i] + exit_level(i)) / 2, exit_level(i)},
                wet(i) ? width(i) : .4 * width(i), width(i));
    }
    std::vector<std::vector<std::int32_t>> near(n);
    for (std::size_t s = 0; s < streams_.size(); ++s) {
        near[streams_[s].cell].push_back(std::int32_t(s));
        for (auto j : grid.neighbors[streams_[s].cell])
            if (j >= 0) near[j].push_back(std::int32_t(s));
    }
    for (std::int32_t i = 0; i < n; ++i) {
        cells_[i].streams = std::int32_t(nearby_.size());
        nearby_.insert(nearby_.end(), near[i].begin(), near[i].end());
    }
    cells_[n].streams = std::int32_t(nearby_.size());
}

Direction Surface::to_grid(Direction d) const {
    const auto q    = d * radius();
    const auto seed = planet_.settings.seed * 0x2545f4914f6cdd1du;
    Direction shift{};
    // Each scale stays well below the slope at which places would begin to overlap.
    double width = 2.6 * cell_width_, share = .18;
    for (int i = 0; i < 4; ++i, width /= 2.7, share *= .75)
        shift = shift + detail::noises(q * (1 / width), seed + 60 + i) * (share * width);
    return normalize(q + shift);
}
Direction Surface::from_grid(Direction point, double within) const {
    auto place = point;
    for (int i = 0; i < 60; ++i) {
        const auto off = point - to_grid(place);
        // Short steps settle even where the grid is squeezed.
        place = normalize(place + off * .75);
        if (dot(off, off) * radius() * radius() < within * within) break;
    }
    return place;
}

Surface::Channel Surface::channel(Direction point, std::int32_t cell) const {
    Channel found;
    const double reach = valley * cell_width_;
    double total       = 0;
    for (auto n = cells_[cell].streams; n < cells_[cell + 1].streams; ++n) {
        const auto& s = streams_[nearby_[n]];
        double best = 1e9, width = 0, level = 0;
        for (int i = 0; i < Stream::pieces; ++i) {
            const auto a = s.points[i], along = s.points[i + 1] - a, to = point - a;
            const double t   = std::clamp(dot(to, along) / dot(along, along), 0., 1.);
            const auto off   = to - along * t;
            const double far = dot(off, off);
            if (far >= best) continue;
            best  = far;
            width = s.widths[i] + (s.widths[i + 1] - s.widths[i]) * t;
            level = s.levels[i] + (s.levels[i + 1] - s.levels[i]) * t;
        }
        const double away = std::sqrt(best) * radius();
        if (away >= reach) continue;
        // Between two rivers the level passes smoothly from one to the other.
        const double edge   = away - width / 2;
        const double beyond = std::max(0., edge), near = 1 / (beyond * beyond + 1);
        const double share = near * near * detail::smooth((reach - away) / (.4 * reach)) + 1e-30;
        total += share, found.level += share * level;
        if (edge < found.edge) found.edge = edge, found.width = width;
    }
    if (total > 0) found.level /= total;
    return found;
}
void Surface::carve(Ground& ground, const Channel& river, Direction vary, double spacing) const {
    using detail::smooth;
    const double away = river.edge + river.width / 2, width = river.width * (1 + .4 * vary.x),
                 half = width / 2;
    // Flat banks, then sides that steepen until they join any natural height.
    const double plain = 1.6 * half + (5 + river.width) * std::max(.25, .6 + vary.y),
                 end = valley * cell_width_ - plain, x = std::max(0., away - plain);
    if (x >= end) return;
    // Settle to the level of the sea or a lake at the mouth, and leave its bed alone.
    const double shore = ground.shore, water = ground.natural - shore;
    const double level = water + (river.level - water) * smooth(shore / 8);
    const double land  = smooth(1 + shore / 3);
    if (land <= 0) return;
    const double bank = level + std::clamp(shore / 2, .1, bank_height);
    const double side = .22 * x * x / (x + 12) / (1 - x / end), round = .3 * x;
    auto lower    = [&](double a, double b) { return (a + b - detail::fold(a - b, round)) / 2; };
    double height = lower(ground.natural, bank + side);
    height += (std::max(height, -lower(-height, side - bank)) - height) * smooth(shore / 2);
    const double shown = spacing > 0 ? smooth(width / spacing - .5) : 1;

    // Real channels deepen with about the three quarter power of their width, and more
    // where they narrow. Pools and shallower crossings follow each other along the way.
    const double root = std::sqrt(river.width);
    const double deep = .21 * root * std::sqrt(root) * (river.width / width) * (1 + .5 * vary.z);
    const double r    = away / half;
    height            = std::min(height, level + std::max(deep * (r * r - 1), -.2 - deep * shown));
    ground.height     = ground.natural + (height - ground.natural) * land;
    if (away < std::min(2.5 * half, plain) && shore > 0) ground.river = level;
    // Sand along the water.
    if (shore > 0)
        ground.shore = std::min(
            shore, std::max(.05, 2.6 * (away - half) / (1.5 + .12 * width)) + (1 - shown) * 20);
}
Surface::Blend Surface::blend(Direction d, std::int32_t& cell) const {
    cell            = grid_.nearest(d, cell);
    const auto a    = grid_.cells[cell];
    const auto& all = grid_.neighbors[cell];
    // One of the triangles around the nearest cell holds the direction.
    double best = -1;
    Blend found{{cell, cell, cell}, {1, 0, 0}};
    for (auto i : all)
        for (auto j : all) {
            if (i < 0 || j < 0 || i == j) continue;
            const auto b = grid_.cells[i], c = grid_.cells[j];
            if (volume(a, b, c) <= 0) continue;
            const auto& near = grid_.neighbors[i];
            if (std::find(near.begin(), near.end(), j) == near.end()) continue;
            const double u = volume(d, b, c), v = volume(a, d, c), w = volume(a, b, d);
            const double total = u + v + w, inside = std::min({u, v, w}) / total;
            if (inside <= best) continue;
            best  = inside;
            found = {{cell, i, j}, {u / total, v / total, w / total}};
        }
    return found;
}
Surface::Ground Surface::sample(Direction d, std::int32_t& cell, double spacing) const {
    const auto point           = to_grid(d);
    const auto [cells, shares] = blend(point, cell);
    double land = 0, water = 0, level = 0, bed = 0;
    Ground ground{};
    Direction slope{};
    for (int i = 0; i < 3; ++i) {
        const auto c  = cells[i];
        const auto& s = cells_[c];
        ground.temperature += shares[i] * planet_.temperature[c];
        ground.rain += shares[i] * planet_.rain[c];
        // Follow each cell, easing from one to the next without a crease.
        const double weight = shares[i] * shares[i];
        if (wet(c)) {
            water += weight, level += weight * planet_.water[c], bed += weight * s.shore;
            continue;
        }
        const Direction g{s.slope.x, s.slope.y, s.slope.z};
        land += weight, slope = slope + g * weight, ground.shore += weight * s.shore;
        ground.height +=
            weight * (planet_.height[c] + land_rise + dot(g, point - grid_.cells[c]) * radius());
    }
    if (land > 0) ground.height /= land, ground.shore /= land, slope = slope * (1 / land);
    if (water > 1e-18) {
        level /= water;
        ground.still = level;
        // The coast runs halfway between land and water whatever their heights, with
        // coves and points of its own. The ground rises and falls from there.
        const auto q      = d * radius();
        const auto seed   = planet_.settings.seed * 0x2545f4914f6cdd1du;
        const double even = (land - water) / (land + water);
        const double side =
            even + (1 - even * even) * (.5 * detail::noise(q * (1 / 190.), seed + 80) +
                                        .22 * detail::noise(q * (1 / 70.), seed + 81));
        const double rise = std::abs(side) * (3 - side * side) / 2;
        if (side > 0) {
            ground.height = level + (ground.height - level) * rise;
            ground.shore *= rise;
        } else {
            ground.shore  = bed / water * rise;
            ground.height = level + ground.shore;
        }
        slope = slope * std::max(0., side);
    }
    if (ground.shore > 0) {
        const double added = detail(d, slope, ground, spacing);
        ground.height += added, ground.shore += added;
    }
    ground.natural = ground.height;

    if (const auto river = channel(point, cell); river.edge < 1e8) {
        // Banks widen and narrow along the way.
        const auto seed = planet_.settings.seed * 0x2545f4914f6cdd1du;
        carve(ground, river, detail::noises(d * (radius() / 110), seed + 70), spacing);
    }
    if (index_.empty()) return ground;
    const auto found = index_.find(bin(d * radius()));
    if (found == index_.end()) return ground;
    for (auto i : found->second.pads) {
        const auto& pad      = planet_.foundations[i];
        const auto delta     = (d - pad.center) * radius();
        const double squared = dot(delta, delta);
        if (squared >= 2.25 * pad.radius * pad.radius) continue;
        // Intersect the radial ray with the plane tangent at the foundation center.
        const double target = (radius() + pad.elevation) / dot(d, pad.center) - radius();
        const double weight = detail::smooth(3 - 2 * std::sqrt(squared) / pad.radius);
        ground.height += weight * (target - ground.height);
        ground.foundation = pad.id;
        break;
    }
    for (auto i : found->second.caves) {
        const auto& c      = planet_.caves[i];
        const auto delta   = (d - c.center) * radius();
        const double dist2 = dot(delta, delta);
        if (dist2 >= cave_reach * cave_reach) continue;
        const double x    = std::abs(dot(delta, cross(c.forward, c.center))),
                     z    = dot(delta, c.forward);
        const double ramp = detail::smooth((z + 19) / 18);
        const double cut =
            6 * ramp * detail::smooth((8 - x) / 5) * detail::smooth((c.length + 6 - z) / 5);
        const double floor = (radius() + c.elevation - cut) / dot(d, c.center) - radius();
        ground.height +=
            detail::smooth((cave_reach - std::sqrt(dist2)) / 7) * (floor - ground.height);
        ground.shelter = detail::smooth((z + 3) / 8) * detail::smooth((9 - x) / 3) *
                         detail::smooth((c.length + 7 - z) / 3);
        ground.excavated = true;
        break;
    }
    return ground;
}
double Surface::detail(Direction d, Direction slope, const Ground& base, double spacing) const {
    using detail::fold, detail::furrows, detail::noise, detail::smooth;
    const auto q       = d * radius();
    const auto seed    = planet_.settings.seed * 0x2545f4914f6cdd1du;
    const double steep = length(slope);
    const double high = smooth((base.height - 500) / 900), hilly = smooth((steep - .06) / .3);
    const double rugged = high + hilly - high * hilly;
    const double warm   = std::max(0., base.temperature);
    const double dry =
        smooth((110 + 10 * warm - base.rain) / 90) * smooth((warm - 3) / 6) * (1 - rugged);
    // Whole regions are flatter or hillier than others.
    const double rolling = .25 + .9 * smooth(noise(q * (1 / 5200.), seed + 1) + .5);

    double sum = 0;
    // Shapes fade in over the levels of detail that can begin to show them.
    auto shown = [&](double width) { return spacing > 0 ? smooth((width / spacing - 2) / 3) : 1; };
    double width = 760, gentle = .06;
    for (int i = 0; i < 5; ++i, width /= 2.03, gentle *= .75) {
        const double part = shown(width);
        if (part <= 0) break;
        const double n =
            noise(q * (1 / width) + Direction{17.3 * i, 9.7 * i, 13.9 * i}, seed + 2 + i);
        const double hill  = n * gentle * rolling * (1 - .6 * dry);
        const double ridge = (.42 - 2 * fold(n, .06)) * .085;
        sum += part * width * (hill + (ridge - hill) * rugged);
    }
    if (steep > .05) {
        // Water cuts gullies straight down a slope, so they repeat across it.
        const auto across  = normalize(cross(d, slope));
        const double depth = smooth((steep - .05) / .35);
        for (double w : {330., 130., 52.})
            if (const double part = shown(w / 2); part > 0)
                sum += part * depth * w * .034 *
                       furrows(q * (1 / w), across, seed + 20 + std::uint64_t(w));
    }
    if (dry > 0) {
        // Dune crests run north and south, across the winds along the equator.
        auto crest = [&](double w, std::uint64_t key) {
            const double n = noise({q.x / w, q.y / (3.5 * w), q.z / w}, seed + key);
            const double c = 1 - std::min(1., fold(n, .04) * 2.2);
            return c * c;
        };
        if (const double part = shown(190); part > 0) sum += part * dry * 13 * crest(190, 40);
        if (const double part = shown(45); part > 0) sum += part * dry * 1.8 * crest(45, 41);
    }
    if (const double part = shown(17); part > 0) {
        sum += part * (.25 + .5 * rugged) * noise(q * (1 / 17.), seed + 50);
        sum += shown(7) * (.07 + .2 * rugged) * noise(q * (1 / 7.), seed + 51);
    }

    // Settle toward the water's edge without ever crossing it.
    sum *= base.shore / (base.shore + 40);
    return sum < 0 ? sum / (1 - 2 * sum / base.shore) : sum;
}
Planet Surface::with_cave(Direction center, Direction forward) const {
    auto copy                 = planet_;
    static_cast<Edits&>(copy) = dig(center, forward);
    return copy;
}
Edits Surface::dig(Direction center, Direction forward) const {
    if (!(std::abs(dot(center, center) - 1) < 1e-9 && length(level(forward, center)) > 1e-6))
        throw std::invalid_argument("Invalid dig direction");
    if (planet_.caves.size() >= max_caves) throw std::runtime_error("Cave limit reached");
    std::int32_t cell      = 0;
    const double elevation = height(center, cell);
    Edits edited           = planet_;
    edited.caves.push_back({center, normalize(level(forward, center)), elevation, 5});
    if (!valid_edits(edited, radius())) throw std::invalid_argument("Dig farther from other edits");
    const auto ahead = edited.caves.back().forward, side = cross(ahead, center);
    // Reserve dry ground for the whole pocket including subsequent extensions.
    for (double x = -cave_reach; x <= cave_reach; x += finest_spacing)
        for (double z = -cave_reach; z <= cave_reach; z += finest_spacing) {
            if (x * x + z * z > cave_reach * cave_reach) continue;
            const auto g =
                sample(normalize(center + (side * x + ahead * z) * (1 / radius())), cell);
            if (g.shore < 1 || std::min(elevation - 6, g.height) <= std::max(g.still, g.river) + .5)
                throw std::invalid_argument("Dig farther from water");
        }
    return edited;
}

double Surface::exterior(Direction d, std::int32_t& cell) const {
    const auto g = sample(d, cell);
    if (!g.excavated) return g.height;
    for (auto id : index_.at(bin(d * radius())).caves) {
        const auto& rock    = roofs_[id];
        const auto up       = normalize(rock.origin);
        const double cosine = dot(d, up);
        if (cosine <= 0) continue;
        const auto ray = d * (length(rock.origin) / cosine);
        const double x = dot(ray, cross(rock.forward, up)) + 8, z = dot(ray, rock.forward);
        constexpr int width = Roof::columns;
        const int rows      = int(rock.offsets.size() / (2 * width));
        if (x < 0 || x > width - 1 || z < 0 || z > rows - 1) continue;
        // Use the same diagonal as the upper triangles of cave_roof.
        const int i = std::min(int(x), width - 2), j = std::min(int(z), rows - 2);
        const int k  = 2 * (j * width + i);
        const auto a = rock.offsets[k], b = rock.offsets[k + 2 * (width + 1)];
        const auto corner = rock.offsets[k + (x - i > z - j ? 2 : 2 * width)];
        const auto normal = cross(b - a, corner - a);
        return std::max(g.height, dot(rock.origin + a, normal) / dot(d, normal) - radius());
    }
    return g.height;
}

Planet Surface::with_foundation(Direction center, double meters) const {
    auto copy                 = planet_;
    static_cast<Edits&>(copy) = level_pad(center, meters);
    return copy;
}
Edits Surface::level_pad(Direction center, double meters) const {
    for (const auto& c : planet_.caves)
        if (length(center - c.center) * radius() < cave_reach + 1.5 * meters)
            throw std::invalid_argument("Too close to a cave");
    if (!(std::abs(dot(center, center) - 1) < 1e-9 && meters >= 2 && meters <= 100))
        throw std::invalid_argument("Invalid foundation size or center");
    if (planet_.foundations.size() >= max_foundations || planet_.next_foundation == UINT64_MAX)
        throw std::runtime_error("Foundation limit reached");
    for (const auto& pad : planet_.foundations)
        if (length(center - pad.center) * radius() < 1.5 * (meters + pad.radius))
            throw std::invalid_argument("Too close to another foundation");
    std::int32_t cell      = 0;
    const double elevation = height(center, cell);
    const auto x =
        normalize(cross(center, std::abs(center.y) < .9 ? Direction{0, 1, 0} : Direction{1, 0, 0}));
    const auto y       = cross(center, x);
    const double reach = 1.5 * meters;
    // Check the apron too, at the same spacing as nearby collision geometry.
    for (double u = -reach; u <= reach; u += finest_spacing)
        for (double v = -reach; v <= reach; v += finest_spacing) {
            if (u * u + v * v > reach * reach) continue;
            const auto spot = sample(normalize(center + (x * u + y * v) * (1 / radius())), cell);
            if (std::min(elevation, spot.height) <= std::max(spot.still, spot.river) + .5 ||
                spot.shore < .5)
                throw std::invalid_argument("Choose dry ground farther from water");
        }
    Edits edited = planet_;
    edited.foundations.push_back({edited.next_foundation++, center, meters, elevation});
    return edited;
}

double Surface::height(Direction d, std::int32_t& cell) const {
    return sample(d, cell).height;
}
static double water_depth(const Surface::Ground& g) {
    // A river may cut below the level of a lake without the lake following it.
    const double floor = g.natural > g.still ? std::max(g.natural, g.height) : g.height;
    return std::max({g.still - floor, g.river - g.height, Surface::dry});
}
double Surface::depth(Direction d, std::int32_t& cell) const {
    return water_depth(sample(d, cell));
}
double Surface::submersion(Point point, std::int32_t& cell) const {
    const double r = length(point);
    if (r <= 0) return 0;
    const auto g       = sample(point * (1 / r), cell);
    const double above = r - radius() - g.height;
    return above < 0 ? 0 : std::max(0., water_depth(g) - above);
}
Point Surface::ground(Direction direction) const {
    std::int32_t cell = 0;
    return direction * (radius() + exterior(direction, cell));
}

Lattice lattice(Tile tile, int detail) {
    if (detail < 0 || detail > 8) throw std::invalid_argument("invalid planet tile detail");
    const int n = 1 << detail;
    // Row i holds n + 1 - i points. Halving edges reproduces the points of finer tiles.
    auto index = [n](int i, int j) { return std::uint32_t(i * (2 * n + 3 - i) / 2 + j); };
    Lattice out;
    auto& points = out.points;
    points.resize(index(n, 0) + 1);
    const auto [a, b, c] = corners(tile);
    points[index(0, 0)] = a, points[index(n, 0)] = b, points[index(0, n)] = c;
    for (int s = n / 2; s > 0; s /= 2)
        for (int i = 0; i <= n; i += s)
            for (int j = 0; i + j <= n; j += s) {
                const bool u = i / s % 2, v = j / s % 2;
                if (!u && !v) continue;
                // With both odd, the edge runs along i + j.
                const int di = u ? s : 0, dj = v ? (u ? -s : s) : 0;
                points[index(i, j)] =
                    middle(points[index(i - di, j - dj)], points[index(i + di, j + dj)]);
            }
    for (int i = 0; i < n; ++i)
        for (int j = 0; i + j < n; ++j) {
            const auto q = index(i + 1, j), r = index(i, j + 1);
            out.indices.insert(out.indices.end(), {index(i, j), q, r});
            if (i + j + 1 < n) out.indices.insert(out.indices.end(), {q, index(i + 1, j + 1), r});
        }
    for (int i = 0; i < n; ++i)
        out.border.push_back(index(i, 0));
    for (int i = 0; i < n; ++i)
        out.border.push_back(index(n - i, i));
    for (int i = 0; i < n; ++i)
        out.border.push_back(index(0, n - i));
    return out;
}

TileMesh Surface::mesh(Tile tile, int detail, const Patch& patch) const {
    auto [points, indices, border] = lattice(tile, detail);
    TileMesh mesh;
    mesh.indices         = std::move(indices);
    const auto [a, b, c] = corners(tile);
    std::int32_t cell    = grid_.nearest(a);
    const auto center    = normalize(a + b + c);
    mesh.origin          = patch.local(center * (radius() + height(center, cell)));
    // Rounding the origin must not move the ground.
    const auto start = patch.planet(mesh.origin);
    mesh.vertices.reserve(points.size());
    for (auto p : points)
        mesh.vertices.push_back(patch.turn_local(p * (radius() + height(p, cell)) - start));
    return mesh;
}
}  // namespace engine::planet
