#pragma once
#include <cstdint>
#include <memory>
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
    bool operator==(const Movement&) const = default;
};
// Shared by the authoritative world and local movement prediction.
engine::SquareGrid make_collision_grid();
engine::PointXZ movement_delta(Movement input);
struct Player {
    PlayerId id;
    int x, z;  // Center in millimeters.
    bool operator==(const Player&) const = default;
};
struct Snapshot {
    std::uint64_t tick = 0;
    std::vector<Player> players;
    bool operator==(const Snapshot&) const = default;
};
using PublishedSnapshot = std::shared_ptr<const Snapshot>;
// The fixed spawn layout is also the initial state for a joining client.
[[nodiscard]] Snapshot spawn_state(PlayerId count);
[[nodiscard]] std::uint64_t state_checksum(std::uint64_t tick, std::span<const Player> players);

// Single simulation thread. Only published snapshots may outlive the world
// or cross threads through an application-owned queue.
class World {
public:
    explicit World(PlayerId player_count);
    // Alternate formations still require ordered IDs and unoccupied spawn points.
    explicit World(std::vector<Player> formation);
    // Require exactly one command per player in ascending ID order.
    [[nodiscard]] bool step(std::span<const Movement> inputs);
    // Publish lazily. All readers of this tick share one immutable player array.
    [[nodiscard]] PublishedSnapshot snapshot() const;
    // Borrowed until the next successful step. Never enqueue this span.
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
    std::vector<Player> players_;  // Live view in stable player-ID order.
    mutable PublishedSnapshot published_;
    engine::SquareGrid grid_;
};
}  // namespace siege
