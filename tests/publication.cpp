#include <algorithm>
#include <iostream>
#include <utility>

#include "siege/breach.h"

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
        auto initial       = simulation.snapshot();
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
}
