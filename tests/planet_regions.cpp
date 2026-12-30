#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "engine/forest.h"
#include "engine/interaction.h"
#include "engine/planet_math.h"
#include "engine/regions.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

// Several movers crossing hexes at once, as on a server. Nothing here opens a window.
using namespace engine::planet;
namespace physics = engine::physics;

int main() {
    const Settings settings{.seed = 37, .level = 6};
    const Grid grid(settings.level);
    const Planet planet = generate(settings, grid);
    const Surface surface(planet, grid);
    const Hexes hexes(surface.radius());
    // A bare sphere isolates local gravity and water from generated slopes and vegetation.
    {
        auto bare = planet;
        std::fill(bare.water.begin(), bare.water.end(), 0.f);
        std::fill(bare.downstream.begin(), bare.downstream.end(), -1);
        std::fill(bare.biome.begin(), bare.biome.end(), Biome::ocean);
        std::fill(bare.height.begin(), bare.height.end(), 0.f);
        const auto up = normalize(Direction{3, -4, 5});
        const auto at = up * surface.radius();
        {
            const Surface land(bare, grid);
            Regions sim(land);
            const auto walker = sim.add_character(at + up * .05);
            for (int i = 0; i < 30; ++i)
                sim.step();
            CHECK(sim.state(walker)->grounded);
            CHECK(sim.set_vertical_motion(walker, {.delta_speed = 5}));
            sim.step();
            CHECK(dot(sim.state(walker)->velocity, up) > 4.5);
            for (int i = 1; i < 30; ++i)
                sim.step();
            const double rise = dot(sim.state(walker)->position - at, up);
            CHECK(rise > 1.1 && rise < 1.4);
            for (int i = 0; i < 60; ++i)
                sim.step();
            CHECK(sim.state(walker)->grounded);
            CHECK(length(sim.state(walker)->position - at) < .06);
        }
        std::fill(bare.height.begin(), bare.height.end(), -10.f);
        const Surface sea(bare, grid);
        std::int32_t cell = 0;
        CHECK(sea.submersion(at + up, cell) == 0);
        CHECK(std::abs(sea.submersion(at - up * 3, cell) - 3) < .001);
        for (unsigned hz : {30u, 60u}) {
            Regions sim(sea, hz);
            const auto swimmer = sim.add_character(at - up * 3);
            for (unsigned i = 0; i < hz * 6; ++i) {
                CHECK(sim.set_vertical_motion(swimmer, {.buoyancy = 1.5f, .drag = 6}));
                sim.step();
            }
            // A 1.8 m cylinder balances gravity at two thirds immersion.
            CHECK(std::abs(sea.submersion(sim.state(swimmer)->position, cell) - 1.2) < .04);
            CHECK(!sim.state(swimmer)->grounded);
            for (unsigned i = 0; i < hz; ++i)
                sim.step();
            CHECK(sea.submersion(sim.state(swimmer)->position, cell) > 5);
        }
    }
    // Different tile groupings must discover the same trees, with dry roots.
    const int sites = tree_level(surface);
    std::optional<Tree> targetTree;
    for (auto biome : {Biome::boreal, Biome::forest, Biome::savanna, Biome::rainforest}) {
        bool found = false;
        for (int i = 0; i < grid.size() && !found; ++i) {
            if (planet.biome[i] != biome) continue;
            const auto tile  = tile_at(surface.from_grid(grid.cells[i]), sites - 3);
            const auto stand = trees(surface, tile);
            for (const auto& tree : stand) {
                auto cell     = i;
                const auto up = normalize(tree.foot);
                CHECK(surface.depth(up, cell) < 0);
                CHECK(tile_at(up, sites) == tree.site);
                const auto single = trees(surface, tree.site);
                CHECK(single.size() == 1 && length(single[0].foot - tree.foot) == 0 &&
                      single[0].variation == tree.variation && single[0].height == tree.height);
                if (planet.biome[cell] != biome) continue;
                found = true;
                if (biome == Biome::forest) targetTree = tree;
            }
        }
        CHECK(found);
    }
    CHECK(targetTree);
    // Target a resource in the headless world, with no active physics region.
    {
        const auto up     = normalize(targetTree->foot);
        const auto north  = normalize(level({0, 1, 0}, up));
        const auto center = targetTree->foot + up * 1.4;
        const auto origin = center - north * 2.;
        const auto hit    = raycast(surface, origin, north, 3);
        CHECK(hit && hit->kind == Target::tree && hit->site == targetTree->site);
        CHECK(std::abs(hit->distance - (2 - targetTree->radius)) < 1e-5);
        CHECK(!raycast(surface, origin, north, 1));
        CHECK(!raycast(surface, origin, north, 3, {.trees = false}));
        const auto touching = overlap(surface, center, .1);
        CHECK(!touching.empty() && touching.front().site == targetTree->site);
        const auto inside = raycast(surface, center, up, 1);
        CHECK(inside && inside->distance == 0);
        const Actor actors[] = {{Target::object, 7, origin + north, .15},
                                {Target::player, 42, origin + north * .5, .2}};
        const auto player    = raycast(surface, origin, north * 2., 3, {}, actors);
        CHECK(player && player->id == 42 && std::abs(player->distance - .3) < 1e-6);
        const auto object = raycast(surface, origin, north, 3, {.players = false}, actors);
        CHECK(object && object->id == 7 && object->kind == Target::object);
        CHECK(overlap(surface, origin, 1.1, {.objects = false}, actors).size() == 1);
    }
    // The same walk should cross the former trunk on a leveled pad.
    {
        const auto up     = normalize(targetTree->foot);
        const auto toward = normalize(level({0, 1, 0}, up));
        const auto edited = surface.with_foundation(up, 12);
        const Surface cleared(edited, grid);
        CHECK(trees(cleared, targetTree->site).empty());
        Regions yard(cleared);
        const auto walker = yard.add_character(targetTree->foot - toward * 2. + up * .15);
        CHECK(yard.set_desired_velocity(walker, toward * 3.));
        for (int i = 0; i < 90; ++i)
            yard.step();
        const auto delta = yard.state(walker)->position - targetTree->foot;
        CHECK(dot(delta, toward) > 1 && std::abs(dot(delta, up)) < .1);
    }
    // The same location has a walkable floor below and solid rock overhead.
    {
        const auto up              = normalize(targetTree->foot);
        const auto north           = normalize(level({0, 1, 0}, up));
        auto edited                = surface.with_cave(up, north);
        edited.caves.back().length = 15;
        const Surface mine(edited, grid);
        Regions area(mine);
        const auto mouth = mine.roofs().front().origin;
        const auto ramp  = mine.ground(normalize(mouth - north * 10.));
        const auto miner = area.add_character(ramp + up * .15);
        const auto above = area.add_character(mouth + north * 6. + up * .2);
        CHECK(area.set_desired_velocity(miner, north * 3.));
        for (int i = 0; i < 360; ++i)
            area.step();
        const auto below = area.state(miner)->position - mouth;
        CHECK(dot(below, north) > 5 && dot(below, up) < -5.8);
        CHECK(std::abs(dot(area.state(above)->position - mouth, up)) < .1);
        CHECK(area.set_desired_velocity(miner, north * -3.));
        for (int i = 0; i < 450; ++i)
            area.step();
        CHECK(dot(area.state(miner)->position - mouth, north) < -10);
    }
    // Cross an open doorway, then stop at the back wall.
    {
        const auto up    = normalize(targetTree->foot);
        const auto north = normalize(level({0, 1, 0}, up));
        auto yard        = surface.with_foundation(up, 12);
        yard.blocks      = {{1, -2.5, 1.5, 3, 3, 3, .25, 1, 1, 1},
                            {1, 2.5, 1.5, 3, 3, 3, .25, 1, 1, 1},
                            {1, 0, 1.5, -3, 8, 3, .25, 1, 1, 1}};
        Surface built(yard, grid);
        Regions room(built);
        const auto walker = room.add_character(targetTree->foot - north * 5. + up * .15);
        CHECK(room.set_desired_velocity(walker, north * 3.));
        for (int i = 0; i < 210; ++i)
            room.step();
        const auto gap = dot(room.state(walker)->position - targetTree->foot, north);
        CHECK(gap > 2.4 && gap < 2.7);
        Edits cleared = yard;
        cleared.blocks.clear();
        built.apply(yard, cleared);
        for (int i = 0; i < 60; ++i)
            room.step();
        CHECK(dot(room.state(walker)->position - targetTree->foot, north) > 4.5);
    }
    // Approach the trunk twice, unloading its region between visits.
    {
        Regions woods(surface);
        const auto& tree  = *targetTree;
        const auto up     = normalize(tree.foot);
        const auto toward = normalize(level({0, 1, 0}, up));
        for (int pass = 0; pass < 2; ++pass) {
            const auto start  = normalize(tree.foot - toward * 2.);
            const auto walker = woods.add_character(surface.ground(start) + up * .15);
            CHECK(woods.set_desired_velocity(walker, toward * 3.));
            for (int i = 0; i < 65; ++i)
                woods.step();
            const auto gap = dot(tree.foot - woods.state(walker)->position, toward);
            std::cout << "trunk gap " << gap << " radius " << tree.radius << "\n";
            CHECK(gap > tree.radius + .19 && gap < tree.radius + .4);
            CHECK(woods.remove(walker) && woods.occupied() == 0);
        }
    }
    const auto a     = hexes.grid().cells[2000],
               b     = hexes.grid().cells[hexes.grid().neighbors[2000][0]];
    const auto edge  = normalize(a + b);
    const auto ahead = normalize(level(b - a, edge)), aside = cross(edge, ahead);
    auto place = [&](double forward, double side) {
        return normalize(edge + (ahead * forward + aside * side) * (1 / surface.radius()));
    };
    const auto here = hexes.at(place(-30, 0)), there = hexes.at(place(30, 0));
    CHECK(here != there);

    Regions regions(surface);
    CHECK(regions.occupied() == 0 && !regions.region(here));
    // Two walk toward each other's hex and one stays behind.
    const auto out  = regions.add_character(surface.ground(place(-30, 0)) + edge * .5);
    const auto back = regions.add_character(surface.ground(place(30, 6)) + edge * .5);
    const auto idle = regions.add_character(surface.ground(place(-60, -40)) + edge * .5);
    CHECK(regions.occupied() == 2 && regions.region(here) && regions.region(there));
    CHECK(regions.set_desired_velocity(out, ahead * 5));
    CHECK(regions.set_desired_velocity(back, ahead * -5));
    double jump = 0;
    int slow    = 0;
    auto last   = std::vector{*regions.state(out), *regions.state(back)};
    for (int i = 0; i < 780; ++i) {
        regions.step();
        for (int k = 0; k < 2; ++k) {
            const auto now    = *regions.state(k ? back : out);
            const double pace = length(now.position - last[k].position) * 60;
            if (i > 60) jump = std::max(jump, pace), slow += pace < 4.7 || !now.grounded;
            last[k] = now;
        }
    }
    std::cout << "fastest " << jump << " m/s at 5 m/s, " << slow << " slow ticks\n";
    CHECK(regions.state(out)->hex == there && regions.state(back)->hex == here);
    CHECK(jump < 5.3 && slow <= 4);
    CHECK(regions.state(idle)->hex == here && regions.state(idle)->grounded);
    CHECK(length(regions.state(idle)->position - surface.ground(place(-60, -40))) < 2);

    // Hexes disappear with their last mover, and handles do not outlive theirs.
    CHECK(regions.remove(out) && !regions.remove(out) && !regions.state(out));
    CHECK(!regions.set_desired_velocity(out, {}));
    CHECK(regions.occupied() == 1 && !regions.region(there));
    CHECK(!regions.state({}) && !regions.remove({}));

    // A thrown, spinning box sails over the border without a change of course.
    const MoverState thrown{.position = surface.ground(place(-5, 20)) + edge * 40,
                            .velocity = ahead * 30,
                            .spin     = aside * 3,
                            .rotation = standing(edge, ahead)};
    const auto box = regions.add_body(physics::Box{{.5f, .5f, .5f}}, thrown);
    CHECK(!regions.set_desired_velocity(box, ahead));
    auto before   = *regions.state(box);
    int crossings = 0;
    for (int i = 0; i < 60; ++i) {
        regions.step();
        const auto now = *regions.state(box);
        crossings += now.hex != before.hex;
        // Only gravity acts, about .16 m/s each tick, besides a little damping.
        CHECK(length(now.velocity - before.velocity) < .2);
        CHECK(length(now.spin - before.spin) < .01);
        const auto p = now.rotation, q = before.rotation;
        CHECK(std::abs(p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w) > .999f);
        CHECK(std::abs(length(now.position - before.position) * 60 - length(now.velocity)) < .1);
        before = now;
    }
    CHECK(crossings == 1 && before.hex == there && regions.occupied() == 2);

    // A mover that cannot be made leaves nothing behind.
    CHECK(regions.remove(box) && regions.occupied() == 1);
    bool refused = false;
    try {
        (void)regions.add_body(physics::Sphere{-1}, thrown);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused && regions.occupied() == 1);
    CHECK(regions.remove(back) && regions.remove(idle));

    // Fall together above the terrain so no slope can stop or deflect the walkers.
    const auto origin = surface.ground(edge) + edge * 40;
    const auto left   = regions.add_character(origin - ahead * 1.5);
    const auto right  = regions.add_character(origin + ahead * 1.5);
    CHECK(regions.occupied() == 2);
    CHECK(regions.set_desired_velocity(left, ahead * 3));
    CHECK(regions.set_desired_velocity(right, ahead * -3));
    for (int i = 0; i < 60; ++i) {
        regions.step();
        const auto gap = dot(regions.state(right)->position - regions.state(left)->position, ahead);
        CHECK(gap > .56 && (i < 30 || gap < .7));
    }
    CHECK(regions.remove(right));
    for (int i = 0; i < 20; ++i)
        regions.step();
    CHECK(dot(regions.state(left)->position - origin, ahead) > .5);
    CHECK(regions.remove(left));

    // A character on one side pushes the real body on the other.
    const auto pusher = regions.add_character(origin - ahead);
    const auto crate  = regions.add_body(
        physics::Box{{.3f, .3f, .3f}},
        {.position = origin + ahead * .35 + edge * .8, .rotation = standing(edge, ahead)});
    CHECK(regions.occupied() == 2);
    CHECK(regions.set_desired_velocity(pusher, ahead * 4));
    for (int i = 0; i < 90; ++i)
        regions.step();
    CHECK(dot(regions.state(crate)->velocity, ahead) > .5);
    CHECK(dot(regions.state(crate)->position - origin, ahead) > .6);
    CHECK(regions.remove(crate) && regions.remove(pusher));

    // Each world must see the other sphere's incoming velocity.
    const auto ball =
        regions.add_body(physics::Sphere{.5f}, {.position = origin - ahead, .velocity = ahead * 4});
    const auto target = regions.add_body(physics::Sphere{.5f}, {.position = origin + ahead * .5});
    for (int i = 0; i < 20; ++i)
        regions.step();
    CHECK(std::abs(dot(regions.state(ball)->velocity, ahead) - 2) < .15);
    CHECK(std::abs(dot(regions.state(target)->velocity, ahead) - 2) < .15);
    CHECK(regions.remove(ball) && regions.remove(target));

    // The intersection of two bisector planes is equidistant from three centers.
    const auto& cells     = hexes.grid();
    const auto& neighbors = cells.neighbors[there];
    int third             = -1;
    for (int n : cells.neighbors[here])
        if (n >= 0 && std::find(neighbors.begin(), neighbors.end(), n) != neighbors.end()) {
            third = n;
            break;
        }
    CHECK(third >= 0);
    auto corner = normalize(cross(b - a, cells.cells[third] - a));
    if (dot(corner, a) < 0) corner = corner * -1;
    const auto high = surface.ground(corner) + corner * 40;
    std::vector<Mover> group;
    for (int hex : {here, there, third}) {
        const auto away   = normalize(level(cells.cells[hex] - corner, corner));
        const auto walker = regions.add_character(high + away * 1.5);
        CHECK(regions.state(walker)->hex == hex);
        CHECK(regions.set_desired_velocity(walker, away * -3));
        group.push_back(walker);
    }
    for (int i = 0; i < 50; ++i) {
        regions.step();
        for (int j = 0; j < 3; ++j) {
            const auto gap = length(regions.state(group[j])->position -
                                    regions.state(group[(j + 1) % 3])->position);
            CHECK(gap > .54 && (i < 30 || gap < .8));
        }
    }
    for (auto walker : group)
        CHECK(regions.remove(walker));
    CHECK(regions.occupied() == 0);
}
