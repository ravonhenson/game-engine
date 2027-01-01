#pragma once

#include <stdexcept>

#include "engine/engine.h"

namespace render_tools {
// Fixed-camera comparisons need the same resident set for both sides.
// Interactive and timed frames always observe the actual per-frame budget.
inline void warm_shadows(engine::Engine& app, const engine::Camera& camera,
                         std::span<const engine::Draw> draws, engine::Lighting lighting) {
    const auto& options = lighting.local_shadows;
    if (options.filter == engine::LocalShadowFilter::off ||
        lighting.points.size() + lighting.spots.size() <= options.max_updates)
        return;
    lighting.temporal_aa = false;
    for (unsigned i = 0; i <= 64; ++i) {
        if (!app.render(camera, draws, {}, lighting))
            throw std::runtime_error("Local shadow preparation failed");
        const auto stats = app.stats().local_shadows;
        if (!stats.deferred || !stats.updated) return;
    }
    throw std::runtime_error("Static local shadow atlas did not settle");
}
}  // namespace render_tools
