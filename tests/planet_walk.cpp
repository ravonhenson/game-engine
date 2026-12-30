#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>
#include <map>
#include <memory>

#include "engine/region.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

namespace {
using namespace engine;
using namespace engine::planet;

double dot(Direction a, Direction b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Direction add(Direction a, Direction b, double k = 1) {
    return {a.x + b.x * k, a.y + b.y * k, a.z + b.z * k};
}
double length(Direction a) {
    return std::sqrt(dot(a, a));
}
Direction unit(Direction a) {
    return add({}, a, 1 / length(a));
}
double gap(Point a, Point b) {
    return length(add(a, b, -1));
}
float speed(Vec3 v) {
    return std::sqrt(engine::dot(v, v));
}

struct World {
    Settings settings{.seed = 37, .level = 6};
    Grid grid{settings.level};
    Planet planet = generate(settings, grid);
    Surface surface{planet, grid};
    Hexes hexes{settings.radius};
};

// Moves one character over the planet, changing region at hex borders.
struct Walker {
    World& world;
    std::unique_ptr<Region> region;
    physics::Character hero;
    Direction heading;
    int crossings = 0;
    double jump   = 0;  // Largest shift caused by a crossing

    Walker(World& w, Direction start, Direction toward) : world(w), heading(toward) {
        const auto up = unit(start);
        // Drop in from above, since feet on a slope would start inside it.
        enter(w.hexes.at(up), add(w.surface.ground(up), up), {});
        for (int i = 0; i < 60; ++i)
            step(0);
    }
    void enter(std::int32_t hex, Point at, Direction velocity) {
        const auto patch = world.hexes.patch(hex);
        const auto local = patch.local(at);
        region           = std::make_unique<Region>(world.surface, patch);
        region->support({&local, 1});
        hero = region->world().create_character(
            {.position = local, .velocity = patch.turn_local(velocity)});
        jump = std::max(jump, gap(at, position()));
    }
    physics::CharacterState state() { return *region->world().character_state(hero); }
    Point position() { return region->patch().planet(state().position); }
    physics::CharacterState step(double pace) {
        const auto at  = position();
        const auto hex = world.hexes.follow(at, region->patch().hex);
        if (hex != region->patch().hex) {
            ++crossings;
            enter(hex, at, region->patch().turn_planet(state().velocity));
        }
        heading = unit(level(heading, unit(at)));
        region->world().set_desired_velocity(hero,
                                             region->patch().turn_local(add({}, heading, pace)));
        const auto local = state().position;
        region->support({&local, 1});
        region->world().step();
        return state();
    }
};

int spaces(World& w) {
    const auto& cells = w.hexes.grid().cells;
    double error      = 0;
    for (std::int32_t hex = 0; hex < std::int32_t(cells.size()); hex += 97) {
        const auto patch = w.hexes.patch(hex);
        CHECK(std::abs(dot(patch.x, patch.y)) < 1e-12 && std::abs(dot(patch.y, patch.z)) < 1e-12);
        CHECK(std::abs(length(patch.x) - 1) < 1e-12 && std::abs(length(patch.z) - 1) < 1e-12);
        for (auto next : w.hexes.grid().neighbors[hex]) {
            if (next < 0) continue;
            // The same place on a border, seen from both sides.
            const auto place = w.surface.ground(unit(add(cells[hex], cells[next])));
            const auto other = w.hexes.patch(next);
            error            = std::max(error, gap(place, patch.planet(patch.local(place))));
            error            = std::max(error, gap(place, other.planet(other.local(place))));
            const auto up    = patch.turn_planet(patch.up(patch.local(place)));
            CHECK(gap(up, unit(place)) < 1e-6);
        }
    }
    std::cout << "largest rounding between spaces " << error * 1000 << " mm\n";
    CHECK(error < .0005);
    return 0;
}

int straight_lines(World& w) {
    // Going all the way around, over both poles, ends where it began and facing the same way.
    const double step = 50;
    const Direction start{.3, 0, std::sqrt(1 - .09)};
    Direction at     = start, heading{0, 1, 0};
    const auto turns = std::int64_t(std::llround(2 * 3.14159265358979 * w.settings.radius / step));
    const double angle = 2 * 3.14159265358979 / double(turns);
    std::int32_t hex   = w.hexes.at(start);
    int crossings      = 0;
    for (std::int64_t i = 0; i < turns; ++i) {
        at              = unit(add(at, heading, std::tan(angle)));
        heading         = unit(level(heading, at));
        const auto next = w.hexes.follow(add({}, at, w.settings.radius), hex);
        crossings += next != hex;
        hex = next;
    }
    const double off = gap(at, start) * w.settings.radius;
    std::cout << "once around: " << crossings << " hexes, " << off * 1000 << " mm from the start\n";
    CHECK(off < .01 && gap(heading, {0, 1, 0}) < 1e-6 && hex == w.hexes.at(start));
    CHECK(crossings > 300);
    return 0;
}

int ground(World& w) {
    double moved = 0, lost = 0;
    for (std::int32_t i = 0; i < w.grid.size(); i += 131) {
        const auto place  = w.surface.from_grid(w.grid.cells[i]);
        std::int32_t cell = i ? i - 1 : 0;
        const auto spot   = w.surface.sample(place, cell);
        CHECK(cell == i);
        // Bending the grid can be undone, and never turns a corner of it inside out.
        lost            = std::max(lost, gap(w.surface.to_grid(place), w.grid.cells[i]));
        moved           = std::max(moved, gap(place, w.grid.cells[i]));
        const auto next = w.grid.neighbors[i];
        const auto a    = w.surface.from_grid(w.grid.cells[next[0]]);
        for (auto j : next) {
            if (j < 0 || j == next[0]) continue;
            const auto b = w.surface.from_grid(w.grid.cells[j]);
            auto turn    = [](Direction p, Direction q, Direction r) {
                return p.x * (q.y * r.z - q.z * r.y) + p.y * (q.z * r.x - q.x * r.z) +
                       p.z * (q.x * r.y - q.y * r.x);
            };
            const auto& near = w.grid.neighbors[next[0]];
            if (std::find(near.begin(), near.end(), j) == near.end()) continue;
            CHECK(turn(place, a, b) *
                      turn(w.grid.cells[i], w.grid.cells[next[0]], w.grid.cells[j]) >
                  0);
        }
        // Detail only decorates the generated planet, and leaves the deep sea alone.
        const double added = std::abs(spot.height - w.planet.height[i]);
        CHECK(added < (w.planet.sea(i) && w.planet.height[i] < -5 ? 1e-3 : 160));
        CHECK((spot.natural < spot.still) == (w.planet.sea(i) || w.planet.biome[i] == Biome::lake));
    }
    std::cout << "grid bent by up to " << moved * w.settings.radius << " m, undone to "
              << lost * w.settings.radius * 1000 << " mm\n";
    CHECK(lost * w.settings.radius < .01);
    // Water is level across a shore, and ground below it is always covered.
    int shores = 0;
    for (std::int32_t i = 0; i < w.grid.size() && shores < 200; i += 7)
        for (auto j : w.grid.neighbors[i]) {
            if (j < 0 || !w.planet.sea(i) || w.planet.sea(j) || w.planet.biome[j] == Biome::lake)
                continue;
            ++shores;
            std::int32_t cell = i;
            int turns         = 0;
            bool under        = true;
            for (int k = 0; k <= 100; ++k) {
                const auto d    = w.surface.from_grid(unit(
                    add(w.grid.cells[i], add(w.grid.cells[j], w.grid.cells[i], -1), k / 100.)));
                const auto spot = w.surface.sample(d, cell);
                CHECK(spot.natural >= 0 || spot.still == 0);
                turns += under != (spot.natural < spot.still);
                under = spot.natural < spot.still;
            }
            CHECK(!under && turns % 2 == 1);
        }
    CHECK(shores > 100);
    double deepest = 0, shallowest = 1e9;
    // Rivers run downhill along their whole length, with water in the middle.
    CHECK(w.surface.streams().size() > 100);
    for (const auto& stream : w.surface.streams()) {
        std::int32_t cell = stream.cell;
        for (int i = 0; i < Stream::pieces; ++i)
            CHECK(stream.levels[i + 1] <= stream.levels[i] + 1e-9);
        const double depth =
            w.surface.depth(w.surface.from_grid(stream.points[Stream::pieces / 2]), cell);
        CHECK(depth > .1);
        if (w.surface.wet(stream.cell)) continue;
        deepest = std::max(deepest, depth), shallowest = std::min(shallowest, depth);
    }
    std::cout << "rivers from " << shallowest << " to " << deepest << " m deep\n";
    CHECK(shallowest < 1 && deepest > 3);
    // Identical on every platform. Change this together with surface_version.
    std::uint64_t sum = 0xcbf29ce484222325u;
    std::int32_t cell = 0;
    for (std::int32_t i = 0; i < w.grid.size(); i += 3) {
        const auto d = unit(add(w.grid.cells[i], w.grid.cells[w.grid.neighbors[i][1]], .4));
        sum = (sum ^ std::bit_cast<std::uint64_t>(w.surface.height(d, cell))) * 0x100000001b3u;
    }
    if (sum != 0xbd51d3409bf75c07u)
        std::cerr << "checksum 0x" << std::hex << sum << std::dec << "u\n";
    CHECK(sum == 0xbd51d3409bf75c07u);
    const int level = tile_level(w.settings.radius, 64);
    // Points of neighboring tiles must meet exactly, across base faces too.
    for (auto d : {Direction{0, 1, 0}, w.grid.cells[0], w.grid.cells[15], unit({.4, -.7, .2})}) {
        const auto tile = tile_at(d, level);
        const auto near = tiles_near(d, 60, w.settings.radius, level);
        CHECK(std::find(near.begin(), near.end(), tile) != near.end());
        const auto patch = w.hexes.patch(w.hexes.at(d));
        std::map<std::array<std::int64_t, 3>, int> uses;  // Edge middles in tenths of millimeters
        for (auto t : near) {
            const auto mesh = w.surface.mesh(t, 2, patch);
            for (std::size_t i = 0; i < mesh.indices.size(); i += 3)
                for (int k = 0; k < 3; ++k) {
                    const auto a = mesh.vertices[mesh.indices[i + k]],
                               b = mesh.vertices[mesh.indices[i + (k + 1) % 3]];
                    const auto m = patch.planet(mesh.origin + (a + b) * .5f);
                    ++uses[{std::llround(m.x * 500), std::llround(m.y * 500),
                            std::llround(m.z * 500)}];
                }
        }
        // Every edge near the middle of the area has a triangle on each side.
        const auto here = w.surface.ground(d);
        int inside = 0, open = 0;
        for (auto& [m, n] : uses) {
            const Point p{m[0] / 500., m[1] / 500., m[2] / 500.};
            if (gap(p, here) > 40) continue;
            ++inside;
            // Rounding may split one edge between adjacent buckets.
            int total = 0;
            for (int x = -1; x <= 1; ++x)
                for (int y = -1; y <= 1; ++y)
                    for (int z = -1; z <= 1; ++z) {
                        auto it = uses.find({m[0] + x, m[1] + y, m[2] + z});
                        total += it == uses.end() ? 0 : it->second;
                    }
            open += total != 2;
        }
        CHECK(inside > 20 && open == 0);
    }
    return 0;
}

int resting() {
    // On a bare sphere nothing should creep, however far from the middle of the hex.
    World flat;
    std::fill(flat.planet.height.begin(), flat.planet.height.end(), 0.f);
    std::fill(flat.planet.water.begin(), flat.planet.water.end(), 0.f);
    // Land would rise a little and gain some detail, so leave only a seabed at sea level.
    std::fill(flat.planet.downstream.begin(), flat.planet.downstream.end(), -1);
    std::fill(flat.planet.biome.begin(), flat.planet.biome.end(), Biome::ocean);
    const Surface bare(flat.planet, flat.grid);
    const auto patch = flat.hexes.patch(1000);
    Region region(bare, patch);
    const auto spot = patch.local(bare.ground(unit(patch.planet({700, 0, 500}))));
    region.support({&spot, 1});
    const auto up   = patch.up(spot);
    const auto hero = region.world().create_character({.position = spot + up * 2});
    const auto ball =
        region.world().create(physics::Sphere{.5f}, {.pose = {spot + up * 3 + Vec3{5, 0, 0}}});
    for (int i = 0; i < 120; ++i)
        region.world().step();
    const auto man  = region.world().character_state(hero)->position;
    const auto rock = region.world().pose(ball)->position;
    for (int i = 0; i < 600; ++i)
        region.world().step();
    const auto state       = *region.world().character_state(hero);
    const float man_drift  = speed(state.position + man * -1),
                rock_drift = speed(region.world().pose(ball)->position + rock * -1);
    std::cout << "drift in 10 s: character " << man_drift * 1000 << " mm, ball "
              << rock_drift * 1000 << " mm\n";
    CHECK(state.grounded && man_drift < .001f && rock_drift < .02f);
    return 0;
}

int walk(World& w, const char* name, Direction start, Direction toward, int ticks, int crossings) {
    Walker walker(w, start, unit(level(toward, unit(start))));
    const auto from  = walker.position();
    const auto plane = unit({from.y * walker.heading.z - from.z * walker.heading.y,
                             from.z * walker.heading.x - from.x * walker.heading.z,
                             from.x * walker.heading.y - from.y * walker.heading.x});
    int airborne = 0, slow = 0;
    double steepest = 0;
    double slowest = 1e9, sideways = 0, sunk = 0;
    for (int i = 0; i < ticks; ++i) {
        const auto state  = walker.step(5);
        const auto at     = walker.position();
        std::int32_t cell = 0;
        airborne += !state.grounded;
        steepest =
            std::max(steepest, std::abs(double(engine::dot(
                                   state.velocity, walker.region->patch().up(state.position)))) /
                                   5);
        slow += speed(state.velocity) < 4.7f;
        slowest  = std::min(slowest, double(speed(state.velocity)));
        sideways = std::max(sideways, std::abs(dot(at, plane)));
        if (i % 60 == 0)
            sunk = std::max(
                sunk, std::abs(length(at) - w.settings.radius - w.surface.height(unit(at), cell)));
    }
    std::cout << name << ": " << walker.crossings << " borders, slowest " << slowest << " m/s ("
              << slow << " slow ticks), steepest " << std::asin(std::min(1., steepest)) * 57.3
              << " degrees, off line " << sideways << " m, off ground " << sunk << " m, jump "
              << walker.jump * 1000 << " mm, airborne " << airborne << " ticks\n";
    CHECK(walker.crossings == crossings && airborne == 0 && walker.jump < .001);
    // Flat feet rest on their uphill edge, so the middle stands a little above a slope.
    // Neither bumps nor the joins between tiles may catch the feet.
    CHECK(slow <= 2 && sideways < .1 && sunk < .25);
    return 0;
}

int falling(World& w) {
    // A fall keeps its speed across a border.
    const auto& hexes = w.hexes.grid();
    const auto next   = hexes.neighbors[500][0];
    const auto up     = unit(add(hexes.cells[500], hexes.cells[next], 1));
    Walker walker(w, up, {1, 0, 0});
    walker.enter(500, add(w.surface.ground(up), up, 80), {});
    for (int i = 0; i < 60; ++i)
        walker.step(0);
    const auto before = walker.state().velocity;
    walker.enter(next, walker.position(), walker.region->patch().turn_planet(before));
    const auto after = walker.step(0);
    CHECK(!after.grounded && speed(before) > 9 &&
          std::abs(speed(after.velocity) - speed(before) - 9.81f / 60) < .02f);
    return 0;
}
}  // namespace

int main() {
    World w;
    CHECK(spaces(w) == 0);
    CHECK(straight_lines(w) == 0);
    CHECK(ground(w) == 0);
    CHECK(resting() == 0);
    CHECK(falling(w) == 0);
    const auto& hexes = w.hexes.grid();
    // Start 50 m short of a border and walk 100 m, first along the crease between two
    // triangles of the coarse grid and then beside it.
    const auto a = hexes.cells[2000], b = hexes.cells[hexes.neighbors[2000][0]];
    const auto edge = unit(add(a, b)), ahead = unit(level(add(b, a, -1), edge));
    const Direction aside{edge.y * ahead.z - edge.z * ahead.y, edge.z * ahead.x - edge.x * ahead.z,
                          edge.x * ahead.y - edge.y * ahead.x};
    const auto start = unit(add(edge, ahead, -50 / w.settings.radius));
    CHECK(walk(w, "crease", start, ahead, 1200, 1) == 0);
    CHECK(walk(w, "border", unit(add(start, aside, 40 / w.settings.radius)), ahead, 1200, 1) == 0);
    CHECK(walk(w, "north pole", {40 / w.settings.radius, 1, 0}, {-1, 0, 0}, 1200, 0) == 0);
}
