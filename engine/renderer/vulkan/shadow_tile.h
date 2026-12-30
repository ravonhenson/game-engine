#pragma once

#include <cmath>
#include <limits>

#include "engine/affine.h"
#include "engine/camera.h"
#include "engine/scene.h"

namespace gpu {
// Conservative XY footprint of lightSpace/splitSpace in shaders/frame.glsl.
// Keep the full light depth. A distant caster can shadow a nearby receiver,
// even if the caster is behind the camera or beyond its far plane.
class ShadowTile {
public:
    ShadowTile(const engine::Lighting& light, const engine::Camera& eye, uint32_t split,
               uint32_t resolution) {
        using namespace engine;
        const float length2 = dot(light.sun_direction, light.sun_direction);
        if (!std::isnormal(length2)) return;
        const auto z = light.sun_direction * (1.f / std::sqrt(length2));
        // Near the shader's choice of up vector, CPU and GPU normalization
        // can select different bases. Keep all casters in that narrow band.
        if (std::abs(std::abs(z.y) - .99f) < 1e-5f) return;
        const Vec3 up   = std::abs(z.y) > .99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        const auto side = affine::cross(up, z);
        x_              = side * (1.f / std::sqrt(dot(side, side)));
        y_              = affine::cross(z, x_);
        origin_         = light.shadow_center;
        float radius    = light.shadow_extent;
        if (light.cascaded_shadows && split < 2) {
            radius *= split == 0 ? .2f : .5f;
            const auto forward = camera_basis(eye.yaw, eye.pitch).forward;
            origin_            = eye.position + forward * (.4f * radius);
        }
        // The shader snaps the projected center to the nearest texel.
        // Expand by a full texel so either rounding direction is safe.
        half_          = radius + 2.f * radius / resolution;
        baseMagnitude_ = norm(origin_) + norm(light.shadow_center) + half_;
    }

    // Three vec4s shared with geometry_cull.comp. A zero extent disables
    // this rejection test when a reliable projection cannot be formed.
    struct Parameters {
        engine::Vec3 x;
        float half;
        engine::Vec3 y;
        float magnitude;
        engine::Vec3 origin;
        float pad;
    };
    Parameters parameters() const { return {x_, half_, y_, baseMagnitude_, origin_, 0}; }

    bool excludes(const engine::Mat4& model, engine::Vec3 center, engine::Vec3 half) const {
        using namespace engine;
        if (!(half_ > 0)) return false;
        const auto a = affine::column(model, 0), b = affine::column(model, 1),
                   c     = affine::column(model, 2);
        const auto delta = affine::point(model, center) + origin_ * -1.f;
        // Include the size of the original operands, since large world or
        // local offsets may cancel during transformation and projection.
        const float magnitude =
            baseMagnitude_ + norm(affine::origin(model)) + norm(a) * (std::abs(center.x) + half.x) +
            norm(b) * (std::abs(center.y) + half.y) + norm(c) * (std::abs(center.z) + half.z);
        const float limit = half_ + 64.f * std::numeric_limits<float>::epsilon() * magnitude;
        // Project the three transformed half-axes, including shear, reflection
        // and nonuniform scale. Only a separating axis permits rejection.
        auto outside = [&](Vec3 axis) {
            const float extent = std::abs(dot(a, axis)) * half.x + std::abs(dot(b, axis)) * half.y +
                                 std::abs(dot(c, axis)) * half.z;
            return std::abs(dot(delta, axis)) > limit + extent;
        };
        return outside(x_) || outside(y_);
    }

private:
    static float norm(engine::Vec3 v) { return std::abs(v.x) + std::abs(v.y) + std::abs(v.z); }
    engine::Vec3 x_{}, y_{}, origin_{};
    float half_ = 0, baseMagnitude_ = 0;
};
}  // namespace gpu
