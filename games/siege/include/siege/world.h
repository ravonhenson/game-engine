#pragma once
#include <cstdint>
#include <span>
#include <vector>

#include "engine/collision.h"
#include "engine/world.h"

namespace siege {
using PlayerId                        = std::uint32_t;
inline constexpr unsigned tick_rate   = 60;
inline constexpr PlayerId max_players = 8192;
inline constexpr int half_extent = 64000, diameter = 500, gate_half_width = 4000;

struct Movement {
    PlayerId id;
    int dx = 0, dz = 0;  // Each axis is -1, 0 or 1.
};
struct Player {
    PlayerId id;
    int x, z;  // Center in millimeters.
    bool operator==(const Player&) const = default;
};
struct Snapshot {
    const std::uint64_t tick;
    const std::vector<Player> players;
    bool operator==(const Snapshot&) const = default;
};

class World {
public:
    explicit World(PlayerId player_count);
    // Require exactly one command per player in ascending ID order.
    [[nodiscard]] bool step(std::span<const Movement> inputs);
    [[nodiscard]] Snapshot snapshot() const { return {tick_, players_}; }
    [[nodiscard]] std::span<const Player> players() const { return players_; }
    [[nodiscard]] std::uint64_t tick() const { return tick_; }
    [[nodiscard]] std::uint64_t checksum() const;

private:
    struct Move {
        Player* row;
        int dx, dz;
    };
    std::uint64_t tick_ = 0;
    engine::World entities_;
    std::vector<Move> moves_;      // Rebuilt by player ID before resolving contacts.
    std::vector<Player> players_;  // Published view in stable player-ID order.
    engine::SquareGrid grid_;
};
}  // namespace siege
