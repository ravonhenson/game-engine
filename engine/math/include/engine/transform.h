#pragma once
#include "engine/math.h"

namespace engine {
struct Quaternion {
    float x{}, y{}, z{}, w{1};
};

// Turns by b, then by a.
constexpr Quaternion operator*(Quaternion a, Quaternion b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
constexpr Quaternion conjugate(Quaternion q) {
    return {-q.x, -q.y, -q.z, q.w};
}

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
