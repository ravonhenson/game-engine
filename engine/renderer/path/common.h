#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>

#include "engine/path_tracer.h"

namespace engine::trace::detail {
using affine::cross;
constexpr float pi       = std::numbers::pi_v<float>;
constexpr float infinity = std::numeric_limits<float>::infinity();
constexpr Vec3 one{1, 1, 1};
inline Vec3 operator-(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator-(Vec3 v) {
    return {-v.x, -v.y, -v.z};
}
inline Vec3 operator*(Vec3 a, Vec3 b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
inline Vec3 operator/(Vec3 a, float b) {
    return a * (1 / b);
}
inline Vec3& operator+=(Vec3& a, Vec3 b) {
    a = a + b;
    return a;
}
inline Vec3 mix(Vec3 a, Vec3 b, float t) {
    return a * (1 - t) + b * t;
}
inline float get(Vec3 a, unsigned k) {
    return k == 0 ? a.x : k == 1 ? a.y : a.z;
}
inline Vec3 low(Vec3 a, Vec3 b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}
inline Vec3 high(Vec3 a, Vec3 b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}
inline Vec3 abs3(Vec3 a) {
    return {std::abs(a.x), std::abs(a.y), std::abs(a.z)};
}
inline float peak(Vec3 a) {
    return std::max(a.x, std::max(a.y, a.z));
}
inline bool finite(Vec3 a) {
    return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}
inline bool positive(Vec3 a) {
    return finite(a) && a.x >= 0 && a.y >= 0 && a.z >= 0;
}
inline float length2(Vec3 a) {
    return dot(a, a);
}
inline float length(Vec3 a) {
    return std::sqrt(length2(a));
}
inline Vec3 unit(Vec3 a, Vec3 alternate = {}) {
    const float n = length2(a);
    return n > 1.e-30f && std::isfinite(n) ? a * (1 / std::sqrt(n)) : alternate;
}
inline float luminance(Vec3 a) {
    return dot(a, {.2126f, .7152f, .0722f});
}
inline float sat(float x) {
    return std::clamp(x, 0.f, 1.f);
}
inline float sq(float x) {
    return x * x;
}
inline Vec3 vec(const float* a) {
    return {a[0], a[1], a[2]};
}
inline void require(bool condition, const char* why) {
    if (!condition) throw std::invalid_argument(why);
}

// A separate stream per (pixel,sample) keeps the image invariant under task
// scheduling, progressive batch size and changes in other paths' lengths.
inline uint32_t scramble(uint32_t a) {
    a ^= a >> 16;
    a *= 0x7feb352du;
    a ^= a >> 15;
    a *= 0x846ca68bu;
    return a ^ (a >> 16);
}
inline float uniform(uint32_t x) {
    return float(x >> 8) * 0x1p-24f;
}
struct Sampler {
    static constexpr uint32_t dimensions = 16;
    uint32_t state;
    const uint32_t* sequence{};
    uint32_t shift{}, dimension{};
    float next() {
        if (sequence && dimension < dimensions) {
            const uint32_t d = dimension++;
            return uniform(sequence[d] + scramble(shift + d * 0xb5297a4du));
        }
        state         = state * 747796405u + 2891336453u;
        uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
        return uniform((word >> 22u) ^ word);
    }
};
struct Counts {
    uint64_t rays{}, shadows{};
};
struct Sample {
    Vec3 direct{}, environment{}, indirect{}, blockedSky{};
    Vec3 primary{}, diffuseSky{}, diffuseBounce{}, diffuseEmitters{}, distantSky{};
    bool hit{};
};
}  // namespace engine::trace::detail
