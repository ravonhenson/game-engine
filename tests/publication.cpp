#include <algorithm>
#include <iostream>
#include <utility>

#include "siege/breach.h"
#include "siege/snapshot_history.h"

#define CHECK(...)                                                                            \
    do {                                                                                      \
        if (!(__VA_ARGS__)) {                                                                 \
            std::cerr << "Publication failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                                         \
        }                                                                                     \
    } while (false)

int main() {
    using namespace siege;
    PublishedSnapshot retained;
    {
        World simulation(8192);
        Breach agents(2026);
        auto initial = simulation.snapshot();
        CHECK(*initial == spawn_state(max_players));
        const auto* buffer = initial->players.data();
        retained           = std::move(initial);
        CHECK(retained->players.data() == buffer);
        CHECK(simulation.snapshot() == retained);
        CHECK(!simulation.step({}) && simulation.snapshot() == retained);

        std::vector<Movement> saved;
        std::weak_ptr<const Snapshot> firstStep;
        for (int i = 0; i < 240; ++i) {
            // A recorder reads the generator before the simulation consumes it.
            const auto inputs = agents.commands(simulation);
            saved.assign(inputs.begin(), inputs.end());
            const auto again = agents.commands(simulation);
            CHECK(std::ranges::equal(saved, again));
            CHECK(simulation.step(again));
            if (i == 0) {
                const auto next = simulation.snapshot();
                CHECK(next != retained && next->tick == 1);
                CHECK(std::ranges::equal(next->players, simulation.players()));
                CHECK(next->players.data() != simulation.players().data());
                firstStep = next;
            }
            if (i == 1) CHECK(firstStep.expired());
        }
        CHECK(simulation.checksum() == 11996162437181235753ULL);
    }
    CHECK(retained->tick == 0 && retained->players.size() == 8192);
    CHECK(retained->players.front() == Player{1, 375, -2500});

    {
        World world(2);
        SnapshotHistory history;
        CHECK(!history.latest() && !history.find(0));
        CHECK(history.capture(world));
        CHECK(!world.step({}) && !history.capture(world));
        retained = history.find(0);
        CHECK(retained == world.snapshot() && retained == history.latest());
        const Movement walk[] = {{1, 0, 1}, {2, 0, -1}};
        std::weak_ptr<const Snapshot> first;
        for (unsigned i = 1; i <= SnapshotHistory::capacity; ++i) {
            CHECK(world.step(walk) && history.capture(world));
            CHECK(history.latest() == world.snapshot());
            if (i == 1) first = history.latest();
        }
        CHECK(!history.find(0) && !first.expired());
        {
            const auto before = history.find(1);
            CHECK(before && before->tick == 1 && before->players.front().z == -2450);
            CHECK(world.step(walk) && history.capture(world));
            CHECK(!history.find(1) && first.lock() == before);
        }
        CHECK(first.expired());
        CHECK(history.find(2) && history.find(2)->players.front().z == -2400);
    }
    CHECK(retained->tick == 0 && retained->players.front().z == -2500);
}
