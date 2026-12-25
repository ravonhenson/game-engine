#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace siege {
// Minimal tick contract for the headless build. The caller owns pacing and input collection.
struct Movement {
    int dx = 0, dz = 0;
};
struct Position {
    std::int64_t x = 0, z = 0;
    bool operator==(const Position&) const = default;
};
struct Snapshot {
    std::uint64_t tick = 0;
    std::vector<Position> players;
    bool operator==(const Snapshot&) const = default;
};

class World {
public:
    explicit World(std::size_t player_count);
    // One movement per player in stable slot order. Reject incomplete ticks atomically.
    [[nodiscard]] bool step(std::span<const Movement> inputs);
    [[nodiscard]] Snapshot snapshot() const { return state_; }

private:
    Snapshot state_;
};
}  // namespace siege
