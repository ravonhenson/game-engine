#pragma once

#include <algorithm>

#include "engine/camera.h"
#include "engine/input.h"

namespace sandbox {
struct Actions {
    engine::CameraMotion motion;
    bool quit = false, toggle_shading = false, toggle_outlines = false, toggle_pause = false;
    bool restart = false, step = false, toggle_bounds = false;
};

// These choices belong to the demos. Each viewer can replace any binding.
struct Bindings {
    using Key = engine::Key;
    engine::AxisBinding forward{Key::W, Key::S}, right{Key::D, Key::A}, up{Key::E, Key::Q};
    engine::MouseButton look = engine::MouseButton::Left;
    Key fast = Key::Shift, quit = Key::Escape;
    Key shading = Key::T, outlines = Key::O, pause = Key::Space;
    Key restart = Key::R, step = Key::F, bounds = Key::B;

    Actions read(const engine::Input& input) const {
        const auto drag = input.drag(look);
        return {.motion          = {.forward = forward.read(input),
                                    .right   = right.read(input),
                                    .up      = up.read(input),
                                    .look_x  = drag.x,
                                    .look_y  = drag.y,
                                    .fast    = input.held(fast)},
                .quit            = input.pressed(quit),
                .toggle_shading  = input.pressed(shading),
                .toggle_outlines = input.pressed(outlines),
                .toggle_pause    = input.pressed(pause),
                .restart         = input.pressed(restart),
                .step            = input.pressed(step),
                .toggle_bounds   = input.pressed(bounds)};
    }
};

inline constexpr engine::FlyCamera observatory{.speed              = 2.8f,
                                               .fast_speed         = 6,
                                               .normalize_diagonal = true,
                                               .min                = {-5.7f, .45f, -7.7f},
                                               .max                = {5.7f, 6.5f, 7.7f}};
inline constexpr engine::FlyCamera gatehouse{.fast_speed = 6};
inline constexpr engine::FlyCamera courtyard{
    .min = {-engine::FlyCamera::unlimited, .28f, -engine::FlyCamera::unlimited},
    .max = {engine::FlyCamera::unlimited, 12.f, engine::FlyCamera::unlimited}};

inline float movement_step(float elapsed) {
    return std::clamp(elapsed, 0.f, .05f);
}
}  // namespace sandbox
