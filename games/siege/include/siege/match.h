#pragma once
#include <array>
#include <optional>

#include "siege/world.h"

namespace siege {
// Local melee is a separate game mode. Movement reuses World's contact rules.
// None of these fields are part of a network snapshot or a benchmark replay.
struct Order {
    int dx{}, dz{};
    bool attack{};
};
struct Fighter {
    unsigned health{}, down{}, shield{}, cooldown{}, hurt{};
    PlayerId target{};
    unsigned knockdowns{};
    bool operator==(const Fighter&) const = default;
};
struct Round {
    PublishedSnapshot movement;
    std::vector<Fighter> fighters;  // Same stable ID order as movement.
    std::array<unsigned, 2> score{};
};

class Match {
public:
    static constexpr unsigned duration = 30 * tick_rate;
    static constexpr unsigned recovery = 2 * tick_rate, shield = tick_rate / 2, swing = 36,
                              flash = 12;
    static constexpr PlayerId limit = 512;
    static constexpr unsigned health(PlayerId id) { return id <= 2 ? 6 : 3; }

    explicit Match(PlayerId count);
    // An absent order hands the coral captain back to the bot. A present, empty
    // order holds position. Invalid orders and finished rounds never advance.
    [[nodiscard]] bool step(std::optional<Order> captain = {});
    [[nodiscard]] std::shared_ptr<const Round> snapshot() const;

private:
    World world_;
    std::vector<Movement> inputs_;
    std::vector<Fighter> fighters_;
    std::array<unsigned, 2> score_{};
    mutable std::shared_ptr<const Round> published_;
};
}  // namespace siege
