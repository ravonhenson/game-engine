#pragma once

#include <array>

#include "playback.h"

namespace battlefield {
// Each uniform occupies two consecutive model slots, one per faction.
struct Uniform {
    const char* mesh;
    float center_y, radius;
};
inline constexpr std::array uniforms{Uniform{"footman", 1, 1.28f}, Uniform{"guard", 1, 1.28f},
                                     Uniform{"bearer", 1.7f, 2.05f}};

inline void equip(std::span<engine::Instance> units) {
    // The recording is in stable player ID order. Distribute the three
    // silhouettes without a mutable random stream or touching the replay.
    for (uint32_t i = 0; i < units.size(); ++i) {
        const auto rank        = ((i + 1) * 2654435761u) >> 24;
        const unsigned uniform = rank < 2 ? 2 : rank < 100 ? 1 : 0;
        units[i].model += 2 * uniform;
    }
}

inline void sample_armies(const Recording& recording, double t, std::span<engine::Instance> units,
                          bool dusk) {
    recording.sample(t, units);
    if (dusk) equip(units);
}
}  // namespace battlefield
