#pragma once
#include "engine/tick_history.h"
#include "siege/world.h"

namespace siege {
// One history per match. Copying a handle keeps a tick alive across ring eviction.
class SnapshotHistory {
public:
    static constexpr std::size_t capacity = 32;

    [[nodiscard]] bool capture(const World& world) {
        return history_.store(world.tick(), world.snapshot());
    }
    [[nodiscard]] PublishedSnapshot find(std::uint64_t tick) const {
        const auto* saved = history_.find(tick);
        return saved ? *saved : nullptr;
    }
    [[nodiscard]] PublishedSnapshot latest() const {
        const auto* saved = history_.latest();
        return saved ? *saved : nullptr;
    }

private:
    engine::TickHistory<PublishedSnapshot, capacity> history_;
};
}  // namespace siege
