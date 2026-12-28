#pragma once

#include <chrono>

#include "controls.h"
#include "engine/engine.h"

namespace sandbox {
// Interactive demos share a frame clock and navigation. Benchmarks and captures
// supply their own time and never advance this camera.
class Viewer {
    using Clock                 = engine::profile::Clock;
    Clock::time_point previous_ = Clock::now();

public:
    explicit Viewer(engine::FlyCamera settings) : flight(settings) {}

    engine::FlyCamera flight;
    Bindings bindings;
    Actions actions;
    engine::Input input;
    float elapsed = 0;

    bool poll(engine::Engine& app, engine::Camera& eye) {
        const auto now     = Clock::now();
        const auto seconds = std::chrono::duration<float>(now - previous_).count();
        previous_          = now;
        return poll(app, eye, seconds);
    }

    bool poll(engine::Engine& app, engine::Camera& eye, float seconds) {
        if (!app.poll(input)) return false;
        actions = bindings.read(input);
        if (actions.quit) return false;
        elapsed = seconds;
        flight.move(eye, actions.motion, movement_step(elapsed));
        return true;
    }
};
}  // namespace sandbox
