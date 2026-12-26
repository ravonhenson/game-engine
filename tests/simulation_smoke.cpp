#include <cstdlib>
#include <iostream>
#include <type_traits>

#include "siege/world.h"

#define CHECK(condition)                             \
    do {                                             \
        if (!(condition)) {                          \
            std::cerr << "Failed: " #condition "\n"; \
            return 1;                                \
        }                                            \
    } while (false)

int main() {
    using namespace siege;
    World world(2);
    const Movement approach[] = {{1, 0, 1}, {2, 0, -1}};
    auto first                = world.snapshot();
    static_assert(std::is_const_v<PublishedSnapshot::element_type>);
    const Movement duplicate[] = {{1, 0, 1}, {1, 0, -1}};
    const Movement invalid[]   = {{1, 1, 1}, {2, 0, -2}};
    CHECK(!world.step({approach, 1}));
    CHECK(!world.step(duplicate));
    CHECK(!world.step(invalid));
    CHECK(world.snapshot() == first);

    for (int i = 0; i < 100; ++i)
        CHECK(world.step(approach));
    CHECK(world.players()[0].z == -250 && world.players()[1].z == 250);
    CHECK(first->tick == 0 && first->players[0].z == -2500);
    World replay(2);
    for (int i = 0; i < 100; ++i)
        CHECK(replay.step(approach));
    CHECK(*replay.snapshot() == *world.snapshot() && replay.checksum() == world.checksum());

    World solo(1);
    auto move = [&](int dx, int dz, int ticks) {
        Movement m{1, dx, dz};
        while (ticks--)
            if (!solo.step({&m, 1})) return false;
        return true;
    };
    CHECK(move(1, 0, 100) && move(0, 1, 100));
    CHECK(solo.players()[0].z == -750);  // blocked by the wall
    CHECK(move(-1, 0, 100) && move(0, 1, 40));
    CHECK(solo.players()[0].z == 1250);  // through the opening
    CHECK(move(-1, 0, 1600) && move(0, 1, 1600));
    CHECK(std::abs(solo.players()[0].x) <= half_extent - diameter / 2);
    CHECK(solo.players()[0].z == half_extent - diameter / 2);

    // Check the grid against every pair in a dense, shifting crowd.
    World crowd(128);
    std::vector<Movement> batch;
    for (int tick = 0; tick < 480; ++tick) {
        batch.clear();
        for (auto p : crowd.players())
            batch.push_back({p.id, (p.x < 0) - (p.x > 0), p.id % 2 ? 1 : -1});
        CHECK(crowd.step(batch));
        auto players = crowd.players();
        for (auto p : players) {
            CHECK(players[p.id - 1] == p);
            CHECK(std::abs(p.z) >= 750 || std::abs(p.x) <= gate_half_width - diameter / 2);
            for (auto q : players.subspan(p.id))
                CHECK(std::abs(p.x - q.x) >= diameter || std::abs(p.z - q.z) >= diameter);
        }
    }
}
