#include "siege/world.h"

namespace siege {
World::World(std::size_t player_count) {
    state_.players.resize(player_count);
}

bool World::step(std::span<const Movement> inputs) {
    if (inputs.size() != state_.players.size()) return false;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        state_.players[i].x += inputs[i].dx;
        state_.players[i].z += inputs[i].dz;
    }
    ++state_.tick;
    return true;
}
}  // namespace siege
