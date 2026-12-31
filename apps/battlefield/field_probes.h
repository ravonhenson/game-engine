#pragma once

#include <algorithm>
#include <iostream>

#include "engine/engine.h"
#include "engine/probe_rays.h"

namespace battlefield {
// These distances belong to the courtyard. Follow the front rank in a low
// view and the ground under the crosshair in an overhead view. Keep the fine
// cells at soldier height when the camera looks across the battlefield.
struct FieldProbes : engine::ProbeSequence {
    FieldProbes(const engine::Engine& app, bool requested) : ProbeSequence{app, requested} {
        if (requested)
            std::cerr << (enabled ? "Live probes enabled (4 levels)\n"
                                  : "Ray queries unavailable, using standard lighting\n");
    }
    void apply(engine::Lighting& light, const engine::Camera& eye) {
        if (!enabled) return;
        const auto direction = engine::camera_basis(eye.yaw, eye.pitch).forward;
        const float height   = std::max(0.f, eye.position.y - 1.2f);
        const float depth =
            std::clamp(height / std::max(.01f, -direction.y), 4.f, std::max(14.f, 1.5f * height));
        auto focus = eye.position + direction * depth;
        focus.y    = 1.2f;
        ProbeSequence::apply(light, engine::ProbeGrid::around(focus, 1.25f, {10, 6, 10}, 4));
    }
};
}  // namespace battlefield
