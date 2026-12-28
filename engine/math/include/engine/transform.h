#pragma once
#include "engine/math.h"

namespace engine {
struct Quaternion {
    float x{}, y{}, z{}, w{1};
};

struct Transform {
    Vec3 translation{};
    Quaternion rotation{};
    Vec3 scale{1, 1, 1};
};

inline bool is_finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool is_unit(Quaternion q) {
    return std::abs(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w - 1.f) < 1.e-5f;
}

// Scale local axes, rotate by a unit quaternion, then translate.
inline Mat4 model_matrix(const Transform& transform) {
    const auto [p, q, k]    = transform;
    const auto [x, y, z, w] = q;
    return {(1 - 2 * (y * y + z * z)) * k.x,
            2 * (x * y + z * w) * k.x,
            2 * (x * z - y * w) * k.x,
            0,
            2 * (x * y - z * w) * k.y,
            (1 - 2 * (x * x + z * z)) * k.y,
            2 * (y * z + x * w) * k.y,
            0,
            2 * (x * z + y * w) * k.z,
            2 * (y * z - x * w) * k.z,
            (1 - 2 * (x * x + y * y)) * k.z,
            0,
            p.x,
            p.y,
            p.z,
            1};
}
}  // namespace engine
