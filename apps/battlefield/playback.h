#pragma once
#include <span>
#include <vector>

#include "engine/scene.h"
#include "siege/replay.h"

namespace battlefield {
inline constexpr unsigned joints = 10, frames = 32;
std::vector<engine::Mat4> gait();
// The wider sphere includes outstretched swords and fallen standards.
inline constexpr float melee_bounds = 1.6f;
void add_actions(std::vector<engine::Mat4>& palette);

// Live presentation uses only two consecutive published ticks. Reject gaps,
// changed rosters and extrapolation without touching the last displayed frame.
[[nodiscard]] bool interpolate(const siege::Snapshot& previous, const siege::Snapshot& current,
                               double alpha, std::span<engine::Instance> output);
void still(const siege::Snapshot& state, std::span<engine::Instance> output);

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
