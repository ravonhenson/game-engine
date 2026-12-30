#pragma once
#include <cmath>
#include <iostream>
#include <numbers>

#include "engine/path_tracer.h"

#define CHECK(...)                                                                          \
    do {                                                                                    \
        if (!(__VA_ARGS__)) {                                                               \
            std::cerr << "Path tracing check failed at " << __LINE__ << " " << #__VA_ARGS__ \
                      << "\n";                                                              \
            return 1;                                                                       \
        }                                                                                   \
    } while (false)

namespace test {
using namespace engine;
using namespace engine::trace;
constexpr float pi = std::numbers::pi_v<float>;
constexpr Vec3 white{1, 1, 1};
inline assets::Geometry panel() {
    assets::Geometry result;
    result.vertices = {{{-1, -1, 0}, {0, 0, 1}, {0, 1}, {}},
                       {{1, -1, 0}, {0, 0, 1}, {1, 1}, {}},
                       {{1, 1, 0}, {0, 0, 1}, {1, 0}, {}},
                       {{-1, 1, 0}, {0, 0, 1}, {0, 0}, {}}};
    result.indices  = {0, 1, 2, 0, 2, 3};
    return result;
}
inline Draw& add(Scene& scene, float z, float size = 1) {
    if (scene.meshes.empty()) scene.add_mesh(panel());
    auto& item              = scene.draws.emplace_back();
    item.mesh.id            = 1;
    item.position.z         = z;
    item.scale              = {size, size, 1};
    item.material.roughness = 1;
    return item;
}
inline Lighting dark() {
    Lighting l;
    l.environment   = 0;
    l.sun_direction = {0, 0, 1};
    l.sun_radiance  = {};
    return l;
}
inline bool close(float a, float b, float tolerance = .00001f) {
    return std::isfinite(a) && std::abs(a - b) <= tolerance;
}
inline bool close(Vec3 a, Vec3 b, float tolerance = .00001f) {
    return close(a.x, b.x, tolerance) && close(a.y, b.y, tolerance) && close(a.z, b.z, tolerance);
}
inline Settings center() {
    return {1, 1, 137, 0, 1};
}
template <class F>
bool rejects(F f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}
}  // namespace test
