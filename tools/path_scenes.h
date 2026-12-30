#pragma once
#include <cmath>
#include <numbers>
#include <utility>

#include "engine/path_tracer.h"

namespace reference {
// A small closed lighting rig requiring no downloads. The open front faces
// the camera. Both renderers receive the same indexed geometry and transforms.
inline engine::trace::Scene room(bool area, engine::ModelInfo& info, engine::Lighting& light) {
    using namespace engine;
    trace::Scene scene;
    auto face = [](assets::Geometry& g, Vec3 p, Vec3 x, Vec3 y, Vec3 n) {
        const auto i = uint32_t(g.vertices.size());
        for (unsigned k = 0; k < 4; ++k) {
            const float u = k == 1 || k == 2 ? 1.f : 0.f, v = k >= 2 ? 1.f : 0.f;
            const auto q = p + x * (2 * u - 1) + y * (2 * v - 1);
            g.vertices.push_back({{q.x, q.y, q.z}, {n.x, n.y, n.z}, {u, v}, {}});
        }
        g.indices.insert(g.indices.end(), {i, i + 1, i + 2, i, i + 2, i + 3});
    };
    const Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    assets::Geometry plane, cube, sphere;
    face(plane, {}, x, y, z);
    for (float sign : {-1.f, 1.f}) {
        face(cube, x * sign, y, z * sign, x * sign);
        face(cube, y * sign, z, x * sign, y * sign);
        face(cube, z * sign, x, y * sign, z * sign);
    }
    constexpr uint32_t segments = 64, rings = 32;
    constexpr float pi = std::numbers::pi_v<float>;
    for (uint32_t j = 0; j <= rings; ++j) {
        const float a = pi * j / rings;
        const float r = j == 0 || j == rings ? 0 : std::sin(a);
        for (uint32_t i = 0; i < segments; ++i) {
            const float b = 2 * pi * i / segments;
            const Vec3 p{r * std::cos(b), std::cos(a), r * std::sin(b)};
            sphere.vertices.push_back({{p.x, p.y, p.z}, {p.x, p.y, p.z}, {}, {}});
            if (j < rings) {
                const uint32_t l = j * segments + i, h = j * segments + (i + 1) % segments;
                if (j) sphere.indices.insert(sphere.indices.end(), {l, h, l + segments});
                if (j + 1 < rings)
                    sphere.indices.insert(sphere.indices.end(), {h, h + segments, l + segments});
            }
        }
    }
    const auto panel = scene.add_mesh(std::move(plane));
    const auto block = scene.add_mesh(std::move(cube));
    const auto ball  = scene.add_mesh(std::move(sphere));
    auto add = [&](Mesh mesh, Vec3 tint, Vec3 position, Vec3 scale, float yaw = 0) -> Draw& {
        auto& d              = scene.draws.emplace_back();
        d.mesh               = mesh;
        d.position           = position;
        d.scale              = scale;
        d.yaw                = yaw;
        d.material.tint      = tint;
        d.material.roughness = .78f;
        d.object_id          = ObjectId::create();
        return d;
    };
    const Vec3 neutral{.72f, .70f, .65f};
    auto wall = [&](Vec3 tint, Vec3 p, Vec3 u, Vec3 v, Vec3 n) -> Draw& {
        auto& d = add(panel, tint, p, {1, 1, 1});
        d.world_matrix =
            Mat4{u.x, u.y, u.z, 0, v.x, v.y, v.z, 0, n.x, n.y, n.z, 0, p.x, p.y, p.z, 1};
        return d;
    };
    wall(neutral, {0, 1, -1}, x, y, z);
    wall(neutral, {0, 0, 0}, x, z * -1, y);
    wall(neutral, {0, 2, 0}, x, z, y * -1);
    wall({.68f, .054f, .04f}, {-1, 1, 0}, z * -1, y, x);
    wall({.045f, .44f, .17f}, {1, 1, 0}, z, y, x * -1);
    add(block, {.68f, .7f, .72f}, {-.37f, .59f, -.32f}, {.285f, .59f, .32f}, -.32f);
    add(block, {.74f, .72f, .69f}, {.39f, .16f, .2f}, {.36f, .16f, .36f}, .26f);
    auto& metal              = add(ball, {.92f, .62f, .28f}, {.39f, .65f, .2f}, {.33f, .33f, .33f});
    metal.material.roughness = .23f;
    metal.material.metallic  = .94f;
    auto& ceramic = add(ball, {.48f, .59f, .69f}, {-.48f, .24f, .47f}, {.24f, .24f, .24f});
    ceramic.material.roughness = .38f;

    light.sun_radiance = {};
    light.environment  = 0;
    light.shadows      = false;
    if (area) {
        auto& lamp              = wall({}, {0, 1.992f, .04f}, x * .36f, z * .31f, y * -1);
        lamp.material.emissive  = {14, 13.3f, 12};
        lamp.material.roughness = 1;
    } else {
        info.points.push_back({{.05f, 1.84f, .18f}, {3.3f, 3.15f, 2.95f}, 0, {}, .08f});
        light.points = info.points;
    }
    info.views.push_back({"Front", {{0, 1, 3.65f}, 0, 0, .01f, 24.f, 2.48f}});
    info.min = {-1, 0, -1};
    info.max = {1, 2, 1};
    for (const auto& d : scene.draws)
        info.triangles += scene.meshes[d.mesh.id - 1].indices.size() / 3;
    return scene;
}
}  // namespace reference
