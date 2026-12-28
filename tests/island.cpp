#include <cmath>
#include <iostream>
#include <limits>

#include "island/world.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)
int main() {
    using namespace island;
    World a;
    const auto path = a.route();
    CHECK(path.size() > 1 && a.tick() == 0 && a.courier());
    for (size_t i = 1; i < path.size(); ++i) {
        const auto p = path[i], q = path[i - 1];
        CHECK(p.y > a.water() && std::abs(p.y - q.y) <= .6f);
        CHECK(std::abs(p.x - q.x) + std::abs(p.z - q.z) == engine::terrain::spacing);
    }
    const auto initial = a.revision(), base = a.terrain_revision();
    for (int i = 0; i < 75; ++i)
        a.step();
    CHECK(a.tick() == 75 && a.revision() == initial && a.terrain_revision() == base);
    // The old gallery preview sampled the courier at 1.25 seconds (4.375 cells).
    CHECK(path.size() > 5);
    const auto expected = path[4] * .625f + path[5] * .375f;
    const auto actual   = a.courier().value();
    CHECK(actual.x == expected.x && actual.y == expected.y && actual.z == expected.z);
    const auto site = a.sites().front();
    CHECK(!a.update(site) && !a.remove(0));
    CHECK(!a.set_water(5) && !a.place(Kind::stone, 100, 0));
    CHECK(!a.generate({.frequency = -1.f}));
    auto invalid = site;
    invalid.x    = std::numeric_limits<float>::quiet_NaN();
    CHECK(!a.update(invalid) && a.revision() == initial);
    invalid        = site;
    invalid.amount = Site::max_amount + 1;
    CHECK(!a.update(invalid) && a.revision() == initial);
    invalid        = site;
    invalid.radius = Site::min_radius - .1f;
    CHECK(!a.update(invalid) && a.revision() == initial);
    CHECK(a.set_water(4) && a.route().empty() && !a.courier());
    CHECK(a.terrain_revision() == base && a.revision() == initial + 1);
    CHECK(a.set_water(0) && a.courier());
    CHECK(a.remove(site.id) && a.route().empty());
    auto id = a.place(Kind::spawn, site.x, site.z);
    CHECK(id && a.find(*id) && !a.route().empty());
    auto spawn = *a.find(*id);
    spawn.x += 1;
    CHECK(a.update(spawn) && a.route().front().x == spawn.x);
    CHECK(a.terrain_revision() == base);
    CHECK(a.sculpt(0, 0, 1.5f, 2) && a.terrain_revision() == base + 1);
    CHECK(a.generate({.seed = 38}) && a.terrain_revision() == base + 2);
    CHECK(a.terrain().edits()[engine::terrain::index(48, 48)] == 2);
    CHECK(a.tick() == 75);
    PublishedSnapshot retained;
    {
        World live;
        retained = live.snapshot();
        CHECK(retained == live.snapshot() && retained->tick == 0);
        live.step();
        const auto next = live.snapshot();
        CHECK(next != retained && next->tick == 1 && next->map == retained->map);
        CHECK(!live.set_water(9) && live.snapshot() == next);
        CHECK(live.set_water(4));
        const auto edited = live.snapshot();
        CHECK(edited->tick == next->tick && edited->map != next->map);
        CHECK(!edited->courier && edited->map->terrain == next->map->terrain);
        CHECK(live.remove(1) &&
              live.snapshot()->map->sites.size() + 1 == retained->map->sites.size());
        CHECK(live.sculpt(0, 0, 1, 2));
        CHECK(live.snapshot()->map->terrain != retained->map->terrain);
    }
    CHECK(retained->courier && retained->map->water == 0 && retained->map->sites.front().id == 1);
    CHECK(retained->map->terrain->edits()[engine::terrain::index(48, 48)] == 0);
}
