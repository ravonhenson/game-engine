#include "siege/prediction.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace siege {
Predictor::Predictor(PlayerId local, const Snapshot& spawn)
    : count_(spawn.players.size()),
      local_(local),
      grid_(make_collision_grid()),
      scratch_(make_collision_grid()) {
    if (!local || local > count_ || count_ > max_players)
        throw std::invalid_argument("player outside roster");
    restore(spawn);
    status_.sent  = spawn.tick;
    status_.input = {local};
}

void Predictor::restore(const Snapshot& state) {
    if (state.players.size() != count_) throw std::invalid_argument("changed roster");
    // Validate the entire incoming roster before replacing the working grid.
    scratch_.clear();
    for (unsigned i = 0; i < count_; ++i) {
        const auto& p = state.players[i];
        if (p.id != i + 1 || !scratch_.insert({p.x, p.z}))
            throw std::invalid_argument("invalid authoritative positions");
    }
    std::swap(grid_, scratch_);
    status_.position  = state.players[local_ - 1];
    status_.confirmed = state.tick;
}

void Predictor::apply(Pending& command) {
    auto& p           = status_.position;
    const auto result = grid_.slide({p.x, p.z}, movement_delta(command.movement));
    p.x               = result.x;
    p.z               = result.z;
    command.result    = p;
}

void Predictor::submit(std::uint64_t tick, Movement input) {
    if (tick <= status_.sent || tick - status_.sent != 1 || input.id != local_ || input.dx < -1 ||
        input.dx > 1 || input.dz < -1 || input.dz > 1)
        throw std::invalid_argument("invalid local input sequence");
    if (pending_.size() == capacity) {
        pending_.pop_front();
        status_.suspended = true;
    }
    pending_.push_back({tick, input});
    status_.sent  = tick;
    status_.input = input;
    if (!status_.suspended) apply(pending_.back());
}

bool Predictor::reconcile(const Snapshot& state) {
    if (state.tick <= status_.confirmed) return false;
    if (state.tick > status_.sent) throw std::invalid_argument("snapshot ahead of inputs");
    restore(state);
    status_.error_mm = 0;
    while (!pending_.empty() && pending_.front().tick <= state.tick) {
        const auto& past = pending_.front();
        if (past.tick == state.tick && past.result.id) {
            // Compare at the same tick, before replaying unacknowledged commands.
            const auto& p    = status_.position;
            status_.error_mm = std::hypot(float(p.x - past.result.x), float(p.z - past.result.z));
            status_.peak_mm  = std::max(status_.peak_mm, status_.error_mm);
            if (status_.error_mm > 0) ++status_.corrections;
        }
        pending_.pop_front();
    }
    // After a long blackout, resume once history covers the entire replay.
    status_.suspended = !pending_.empty() && pending_.front().tick - state.tick != 1;
    if (!status_.suspended) {
        for (auto& command : pending_)
            apply(command);
        status_.replayed += pending_.size();
    }
    return true;
}
}  // namespace siege
