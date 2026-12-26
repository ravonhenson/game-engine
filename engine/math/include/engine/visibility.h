#pragma once

#include <array>
#include <cmath>

#include "engine/math.h"

namespace engine {
struct Plane {
    Vec3 normal;
    float offset;
};
struct Frustum {
    std::array<Plane, 6> planes;
    // Vulkan clip inequalities: -w <= x,y <= w and 0 <= z <= w.
    explicit Frustum(const Mat4& matrix) {
        for (int i = 0; i < 6; ++i) {
            auto coefficient = [&](int column) {
                const auto* c = matrix.data() + 4 * column;
                return (i == 4 ? 0.f : c[3]) + (i % 2 ? -1.f : 1.f) * c[i / 2];
            };
            const Vec3 n{coefficient(0), coefficient(1), coefficient(2)};
            const float inv = 1.f / std::sqrt(dot(n, n));
            planes[i]       = {n * inv, coefficient(3) * inv};
        }
    }
    bool intersects(Vec3 center, float radius) const {
        for (auto p : planes)
            if (dot(p.normal, center) + p.offset < -radius) return false;
        return true;
    }
};

// An opaque rectangle parallel to XY. Only a box fully behind its silhouette is hidden.
struct Occluder {
    float min_x, min_y, max_x, max_y, z;
    bool hides(Vec3 eye, Vec3 center, float radius) const {
        const float dz = z - eye.z;
        if (dz == 0 || (center.z - z) * (dz > 0 ? 1.f : -1.f) <= radius) return false;
        for (float side : {-radius, radius}) {
            const float t = dz / (center.z + side - eye.z);
            const auto p  = eye + (center + eye * -1.f) * t;
            if (p.x - t * radius <= min_x || p.x + t * radius >= max_x ||
                p.y - t * radius <= min_y || p.y + t * radius >= max_y)
                return false;
        }
        return true;
    }
};
}  // namespace engine
