#pragma once
#include <istream>
#include <vector>

#include "engine/engine.h"
#include "siege/replay.h"

namespace battlefield {
inline constexpr unsigned joints = 10, frames = 32;
std::vector<engine::Mat4> gait();

// Decode and verify once. The viewer samples an immutable sequence at arbitrary times.
class Recording {
public:
    Recording(unsigned players, unsigned ticks, unsigned seed);
    explicit Recording(siege::Replay& replay);
    unsigned players() const { return count_; }
    unsigned ticks() const { return ticks_; }
    unsigned seed() const { return seed_; }
    double duration() const { return double(ticks_) / siege::tick_rate; }
    size_t bytes() const { return samples_.size() * sizeof(siege::Player); }
    uint64_t checksum() const { return checksum_; }
    void sample(double seconds, std::span<engine::Instance> output) const;

private:
    Recording(unsigned count, unsigned ticks, unsigned seed, siege::Replay* replay);
    unsigned count_, ticks_, seed_;
    uint64_t checksum_{};
    std::vector<siege::Player> samples_;
};
}  // namespace battlefield
