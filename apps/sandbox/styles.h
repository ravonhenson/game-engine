#pragma once

#include <array>

#include "controls.h"
#include "engine/engine.h"

namespace sandbox {
// The sandbox owns the slot order and parameter conventions for its shaders.
inline constexpr engine::EffectId pbr{}, toon{1}, unlit{2}, zine{3};
inline const std::array programs{
    engine::EffectProgram{.surface             = SANDBOX_SHADER_DIR "toon.frag.spv",
                          .resolve             = SANDBOX_SHADER_DIR "toon_resolve.frag.spv",
                          .emissive_parameters = true},
    engine::EffectProgram{SANDBOX_SHADER_DIR "unlit.frag.spv", {}},
    engine::EffectProgram{.surface             = SANDBOX_SHADER_DIR "zine.frag.spv",
                          .resolve             = SANDBOX_SHADER_DIR "zine_resolve.frag.spv",
                          .packed              = true,
                          .emissive_parameters = true}};

inline void outline(engine::Material& material, float print_layer = 0) {
    material.parameters = {1, print_layer, 0};
}

struct Style {
    engine::EffectId effect = toon;
    bool outlines           = true;
    float outline_pixels    = 1.5f;
    float softness = .025f, rim = .28f, fog_density = .028f;
    engine::Vec3 fog_color{.42f, .77f, 1.15f};
    // Linear RGB multipliers and a lower threshold per band.
    std::array<std::array<float, 4>, 4> ramp{{
        {.25f, .32f, .52f, 0},
        {.52f, .59f, .75f, .12f},
        {.94f, .9f, .83f, .43f},
        {1.28f, 1.18f, .94f, .78f},
    }};

    void toggle(const Actions& actions, engine::EffectId alternative) {
        if (actions.toggle_shading) effect = effect == toon ? alternative : toon;
        if (actions.toggle_outlines) outlines = !outlines;
    }

    engine::Lighting apply(engine::Lighting light, float seconds = 0) const {
        light.effect        = effect;
        light.parameters[0] = {outlines ? outline_pixels : 0, seconds, softness, rim};
        light.parameters[1] = {fog_color.x, fog_color.y, fog_color.z, fog_density};
        for (size_t i = 0; i < ramp.size(); ++i)
            light.parameters[i + 2] = ramp[i];
        return light;
    }
};
}  // namespace sandbox
