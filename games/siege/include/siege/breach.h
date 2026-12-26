#pragma once
#include <random>

#include "siege/world.h"

namespace siege {
// Opposing ranks press through the gate, then regroup and reverse every 6 seconds.
// One generator per run. The returned batch stays valid through repeated reads
// of the same target interval. Only a new interval consumes random numbers.
class Breach {
public:
    explicit Breach(std::uint32_t seed) : rng_(seed) {}
    [[nodiscard]] std::span<const Movement> commands(const World& world) {
        const auto interval = world.tick() / (tick_rate / 4);
        const auto players  = world.players();
        if (interval == interval_ && inputs_.size() == players.size()) return inputs_;

        inputs_.resize(players.size());
        for (auto p : players) {
            const int side      = p.id % 2 ? 1 : -1;
            const int direction = (world.tick() / (6 * tick_rate)) % 2 ? -side : side;
            const int x         = direction * 1700 + int(rng_() % 3001) - 1500;
            const int z         = direction * (5500 + int(rng_() % 3001));
            auto steer          = [](int delta) { return (delta > 350) - (delta < -350); };
            inputs_[p.id - 1]   = {p.id, steer(x - p.x), steer(z - p.z)};
        }
        interval_ = interval;
        return inputs_;
    }

private:
    std::mt19937 rng_;
    std::uint64_t interval_ = 0;
    std::vector<Movement> inputs_;
};
}  // namespace siege
