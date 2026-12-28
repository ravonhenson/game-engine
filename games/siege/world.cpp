#include "siege/world.h"

#include <stdexcept>

namespace siege {
namespace {
constexpr engine::RectXZ courtyard{{-half_extent, -half_extent}, {half_extent, half_extent}};
constexpr engine::RectXZ west_wall{{-half_extent, -500}, {-gate_half_width, 500}};
constexpr engine::RectXZ east_wall{{gate_half_width, -500}, {half_extent, 500}};
}  // namespace

engine::SquareGrid make_collision_grid() {
    return engine::SquareGrid(courtyard, diameter / 2, {west_wall, east_wall});
}
engine::PointXZ movement_delta(Movement input) {
    const int speed = input.dx && input.dz ? 35 : 50;
    return {input.dx * speed, input.dz * speed};
}

Snapshot spawn_state(PlayerId count) {
    if (!count || count > max_players) throw std::invalid_argument("invalid player count");
    Snapshot spawn;
    spawn.players.reserve(count);
    for (PlayerId i = 0; i < count; ++i) {
        const int slot = i / 2;
        const int x    = (slot % 2 ? -1 : 1) * (375 + 750 * ((slot % 64) / 2));
        const int z    = (i % 2 ? 1 : -1) * (2500 + 750 * (slot / 64));
        spawn.players.push_back({i + 1, x, z});
    }
    return spawn;
}

World::World(PlayerId count) : World(spawn_state(count).players) {}

World::World(std::vector<Player> formation)
    : players_(std::move(formation)), grid_(make_collision_grid()) {
    const auto count = players_.size();
    if (!count || count > max_players) throw std::invalid_argument("invalid player count");
    moves_.resize(count);
    // Spawn each side together. IDs still alternate sides in the replay protocol.
    for (PlayerId side = 0; side < 2; ++side) {
        for (PlayerId i = side; i < count; i += 2) {
            const auto& player = players_[i];
            if (player.id != i + 1 || !grid_.insert({player.x, player.z}))
                throw std::invalid_argument("invalid spawn layout");
            (void)entities_.create(player);
        }
    }
}

bool World::step(std::span<const Movement> inputs) {
    if (inputs.size() != players_.size()) return false;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto [id, x, z] = inputs[i];
        if (id != i + 1 || x < -1 || x > 1 || z < -1 || z > 1) return false;
    }
    // Gather in storage order. No structural changes occur between this query
    // and the end of collision resolution, so the borrowed rows stay valid.
    entities_.each<Player>([&](engine::Entity, Player& p) {
        const auto& input = inputs[p.id - 1];
        const auto delta  = movement_delta(input);
        moves_[p.id - 1]  = {&p, delta.x, delta.z};
    });
    // Rotate priority by player ID, independently of archetype or chunk order.
    auto i = tick_ % inputs.size();
    for (std::size_t n = 0; n < inputs.size(); ++n) {
        auto [row, dx, dz] = moves_[i];
        auto& p            = *row;
        if (dx || dz) {
            const auto next = grid_.slide({p.x, p.z}, {dx, dz});
            p.x             = next.x;
            p.z             = next.z;
        }
        players_[i] = p;
        if (++i == inputs.size()) i = 0;
    }
    ++tick_;
    published_.reset();
    return true;
}

PublishedSnapshot World::snapshot() const {
    if (!published_) published_ = std::make_shared<const Snapshot>(tick_, players_);
    return published_;
}

std::uint64_t World::checksum() const {
    return state_checksum(tick_, players_);
}

std::uint64_t state_checksum(std::uint64_t tick, std::span<const Player> players) {
    // FNV-1a over explicit little-endian fields, independent of struct padding.
    std::uint64_t hash = 14695981039346656037ULL;
    auto word          = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            hash = (hash ^ (v & 255)) * 1099511628211ULL;
            v >>= 8;
        }
    };
    word(static_cast<std::uint32_t>(tick));
    word(static_cast<std::uint32_t>(tick >> 32));
    for (auto p : players) {
        word(p.id);
        word(p.x);
        word(p.z);
    }
    return hash;
}
}  // namespace siege
