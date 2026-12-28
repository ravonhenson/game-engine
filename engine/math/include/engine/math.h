#pragma once

#include <array>
#include <cmath>

namespace engine {
struct Vec3 {
    float x = 0, y = 0, z = 0;
    constexpr bool operator==(const Vec3&) const = default;
    constexpr Vec3 operator+(Vec3 v) const { return {x + v.x, y + v.y, z + v.z}; }
    constexpr Vec3 operator*(float scale) const { return {x * scale, y * scale, z * scale}; }
};

constexpr float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

struct Basis {
    Vec3 right, up, forward;
};

// Right-handed, Y up. Positive yaw turns toward +X, positive pitch looks up.
inline Basis camera_basis(float yaw, float pitch = 0) {
    const float s = std::sin(yaw), c = std::cos(yaw), p = std::sin(pitch), q = std::cos(pitch);
    return {{c, 0, s}, {-s * p, q, c * p}, {s * q, p, -c * q}};
}

using Mat4 = std::array<float, 16>;  // column-major, multiplies column vectors
inline Mat4 model_matrix(Vec3 t, Vec3 k, float yaw) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    return {k.x * c, 0, -k.x * s, 0, 0, k.y, 0, 0, k.z * s, 0, k.z * c, 0, t.x, t.y, t.z, 1};
}

// The renderer and in-game picking share the same perspective.
inline constexpr float view_near = .05f, view_far = 120.f, view_focal_length = 1.55f;
// Perspective with [0,1] depth and screen Y down. Requires aspect > 0 and 0 < nearZ < farZ.
inline Mat4 view_projection(Vec3 eye, float yaw, float pitch, float aspect, float nearZ = view_near,
                            float farZ = view_far, float focalLength = view_focal_length) {
    const auto [r, u, f] = camera_basis(yaw, pitch);
    const float x = focalLength / aspect, y = -focalLength, z = farZ / (farZ - nearZ);
    return {x * r.x,
            y * u.x,
            z * f.x,
            f.x,
            x * r.y,
            y * u.y,
            z * f.y,
            f.y,
            x * r.z,
            y * u.z,
            z * f.z,
            f.z,
            -x * dot(r, eye),
            -y * dot(u, eye),
            -z * (dot(f, eye) + nearZ),
            -dot(f, eye)};
}
}  // namespace engine
