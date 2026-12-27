#pragma once

#include <deque>

#include "siege/world.h"

namespace siege {
struct Prediction {
    Player position{};
    Movement input{};
    std::uint64_t confirmed{}, sent{}, corrections{}, replayed{};
    float error_mm{}, peak_mm{};
    bool suspended{};
};

// Predict one player against the last known positions of everyone else.
// The server seals exactly one movement per tick. Its tick acknowledges that
// input slot even when the server substituted neutral movement.
class Predictor {
public:
    Predictor(PlayerId local, const Snapshot& spawn);
    void submit(std::uint64_t tick, Movement input);
    // Returns false for late repairs and repeats. They cannot roll back the local player.
    bool reconcile(const Snapshot& state);
    [[nodiscard]] Prediction status() const { return status_; }
    static constexpr std::size_t capacity = 32;

private:
    struct Pending {
        std::uint64_t tick;
        Movement movement;
        Player result{};
    };
    void apply(Pending& pending);
    void restore(const Snapshot& state);
    std::size_t count_;
    PlayerId local_;
    engine::SquareGrid grid_, scratch_;
    std::deque<Pending> pending_;
    Prediction status_;
};
}  // namespace siege
