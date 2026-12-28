#pragma once
#include "engine/input.h"
#include "siege/match.h"

namespace battlefield {
// Poll once per rendered frame. Preserve a tap across a frame with no ticks,
// then use held input only for subsequent catch-up steps.
struct PlayControls {
    using Key = engine::Key;
    bool spectator{}, strike{};

    void read(const engine::Input& keys) {
        if (keys.pressed(Key::F)) {
            spectator = !spectator;
            strike    = false;
        }
        if (!spectator && keys.pressed(Key::Space)) strike = true;
        if (keys.pressed(Key::P)) strike = false;
    }

    std::optional<siege::Order> command(const engine::Input& keys) {
        if (spectator) return {};
        const bool attack = strike || keys.held(Key::Space);
        strike            = false;
        // From the south camera, screen right is world -X.
        return siege::Order{keys.held(Key::A) - keys.held(Key::D),
                            keys.held(Key::W) - keys.held(Key::S), attack};
    }
};
}  // namespace battlefield
