#pragma once

#include "controls.h"
#include "live_feed.h"

namespace battlefield {
struct LiveControls {
    sandbox::Bindings bindings;
    engine::FlyCamera flight = sandbox::courtyard;
    bool predicted = true, smooth = true, overlay = true, follow = true, pbr = false,
         outlines = true;
    bool read(const engine::Input& input, LiveFeed& feed, engine::Camera& eye, float elapsed) {
        using engine::Key;
        const auto actions = bindings.read(input);
        if (actions.quit) return false;
        if (input.pressed(Key::P)) predicted = !predicted;
        if (input.pressed(Key::I)) smooth = !smooth;
        if (input.pressed(Key::H)) overlay = !overlay;
        if (input.pressed(Key::F)) follow = !follow;
        if (actions.toggle_shading) pbr = !pbr;
        if (actions.toggle_outlines) outlines = !outlines;
        const auto& motion = actions.motion;
        if (motion.forward || motion.right || motion.up) follow = false;
        flight.move(eye, motion, sandbox::movement_step(elapsed));
        const auto dx = int(input.held(Key::Right)) - int(input.held(Key::Left));
        const auto dz = int(input.held(Key::Down)) - int(input.held(Key::Up));
        if (actions.toggle_pause)
            feed.automatic();
        else if (feed.manual() || input.pressed(Key::Left) || input.pressed(Key::Right) ||
                 input.pressed(Key::Up) || input.pressed(Key::Down))
            feed.steer(dx, dz);
        return true;
    }
};
}  // namespace battlefield
