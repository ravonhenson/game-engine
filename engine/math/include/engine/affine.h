#pragma once

#include <optional>

#include "engine/math.h"

// Column-major affine transforms, including shear from nested non-uniform scales.
namespace engine::affine {
inline constexpr Mat4 identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

constexpr Vec3 column(const Mat4& m, unsigned i) {
    return {m[4 * i], m[4 * i + 1], m[4 * i + 2]};
}
constexpr Vec3 origin(const Mat4& m) {
    return column(m, 3);
}
constexpr Vec3 vector(const Mat4& m, Vec3 v) {
    return column(m, 0) * v.x + column(m, 1) * v.y + column(m, 2) * v.z;
}
constexpr Vec3 point(const Mat4& m, Vec3 p) {
    return origin(m) + vector(m, p);
}
constexpr Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
constexpr Mat4 compose(const Mat4& parent, const Mat4& local) {
    Mat4 m = identity;
    for (unsigned i = 0; i < 4; ++i) {
        const auto v = i == 3 ? point(parent, origin(local)) : vector(parent, column(local, i));
        m[i * 4]     = v.x;
        m[i * 4 + 1] = v.y;
        m[i * 4 + 2] = v.z;
    }
    return m;
}
inline std::optional<Mat4> inverse(const Mat4& m) {
    const auto x = column(m, 0), y = column(m, 1), z = column(m, 2), t = origin(m);
    const Vec3 a = cross(y, z), b = cross(z, x), c = cross(x, y);
    const float det = dot(x, a);
    if (!std::isnormal(det)) return {};
    const float s = 1 / det;
    Mat4 result{a.x * s, b.x * s, c.x * s, 0, a.y * s,        b.y * s,        c.y * s,        0,
                a.z * s, b.z * s, c.z * s, 0, -dot(a, t) * s, -dot(b, t) * s, -dot(c, t) * s, 1};
    for (float v : result)
        if (!std::isfinite(v)) return {};
    return result;
}
}  // namespace engine::affine
