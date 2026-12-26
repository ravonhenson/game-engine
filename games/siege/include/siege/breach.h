#pragma once
#include <random>

#include "siege/world.h"

namespace siege {
// Opposing ranks press through the gate, then regroup and reverse every 6 seconds.
// Retarget every quarter second. Use raw mt19937 words for portable sequences.
class Breach {
public:
    explicit Breach(std::uint32_t seed) : rng_(seed) {}
    std::span<const Movement> commands(const World& world) {
        if (world.tick() % (tick_rate / 4) == 0 || inputs_.size() != world.players().size()) {
            inputs_.clear();
            for (auto p : world.players()) {
                const int side      = p.id % 2 ? 1 : -1;
                const int direction = (world.tick() / (6 * tick_rate)) % 2 ? -side : side;
                const int x         = direction * 1700 + int(rng_() % 3001) - 1500;
                const int z         = direction * (5500 + int(rng_() % 3001));
                auto steer          = [](int delta) { return (delta > 350) - (delta < -350); };
                inputs_.push_back({p.id, steer(x - p.x), steer(z - p.z)});
            }
        }
        return inputs_;
    }

private:
    std::mt19937 rng_;
    std::vector<Movement> inputs_;
};
}  // namespace siege
