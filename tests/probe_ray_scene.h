#pragma once
#include <algorithm>

#include "path_test.h"

namespace test {
inline ProbeRaySettings raySettings() {
    return {{{-.28f, -.26f, -.31f}, .21f, {4, 3, 4}}, 156, 3, 50};
}

inline Scene rayScene() {
    Scene scene;
    auto plane = panel();
    // Source primitive zero is degenerate and must never renumber the next two.
    plane.indices.insert(plane.indices.begin(), {0, 0, 0});
    plane.vertices[0].color[3] = 55;
    plane.vertices[3].color[3] = 132;
    scene.add_mesh(std::move(plane));
    auto masked = std::make_shared<assets::PreparedImage>();
    const std::array<uint8_t, 16> rgba{255, 255, 255, 255, 255, 255, 255, 0,
                                       255, 255, 255, 0,   255, 255, 255, 255};
    masked->texture               = assets::prepare_texture(2, 2, assets::TextureUse::color, rgba);
    auto& window                  = add(scene, -1, 2);
    window.material.texture       = scene.add_texture({masked});
    window.material.alpha         = {AlphaMode::mask, .96f, .345f};
    window.material.vertex_colors = true;
    window.material.tiling        = -3.2f;
    window.ray_mask               = 1;
    add(scene, -2.5f, 5).ray_mask = 2;
    auto& reflected               = add(scene, 0);
    reflected.world_matrix =
        Mat4{-3, 0, .37f, 0, .8f, 1.7f, .3f, 0, 0, 0, .8f, 0, .12f, 0, 1.68f, 1};
    reflected.mesh                       = scene.add_mesh(panel());
    reflected.material.alpha             = {AlphaMode::blend, .62f, .5f};
    reflected.ray_mask                   = 4;
    reflected.cast_shadows               = false;
    add(scene, -.75f, 10).material.alpha = {AlphaMode::mask, 1, 1.1f};
    for (uint32_t i = 0; i < scene.draws.size(); ++i) {
        scene.draws[i].object_id            = {100 + i};
        scene.draws[i].material.material_id = {200 + i};
    }
    return scene;
}

inline ProbeRaySettings placementGrid() {
    return {{{-2, -.5f, -.5f}, 1, {5, 2, 2}}, 156};
}

// X varies fastest. Each row contains a deep solid, free space, a thin
// mirrored solid, free space and an exterior contact, in that order.
inline Scene placementScene() {
    assets::Geometry cube;
    const std::array<Vec3, 3> axes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    for (int i = 0; i < 3; ++i) {
        for (float sign : {-1.f, 1.f}) {
            const auto n = axes[i] * sign, u = axes[(i + 1) % 3], v = axes[(i + 2) % 3] * sign;
            const auto start = uint32_t(cube.vertices.size());
            for (auto p : {n + u * (-1) + v * (-1), n + u + v * (-1), n + u + v, n + u * (-1) + v})
                cube.vertices.push_back({{p.x, p.y, p.z}, {n.x, n.y, n.z}, {}, {}});
            for (uint32_t k : {0, 1, 2, 0, 2, 3})
                cube.indices.push_back(start + k);
        }
    }
    Scene scene;
    const auto mesh = scene.add_mesh(std::move(cube));
    auto box        = [&](float x, float w, uint8_t mask, Vec3 color) {
        auto& d              = scene.draws.emplace_back();
        d.mesh               = mesh;
        d.position           = {x, 0, 0};
        d.scale              = {w, 2, 2};
        d.ray_mask           = mask;
        d.material.emissive  = color;
        d.material.roughness = 1;
    };
    box(-2, .6f, 1, {1, 0, 0});
    box(.025f, -.05f, 2, {0, 1, 0});
    box(2.2005f, .2f, 4, {0, 0, 1});
    return scene;
}

// Probe 2 can leave the thin slab and still be buried in an enclosing
// box. The slab hides five directions at the proposed destination and a
// small blocker hides one. The remaining eight rays see the box from inside.
inline Scene overlappingSolids() {
    auto scene         = placementScene();
    auto& enclosure    = scene.draws[0];
    enclosure.position = {.1f, -.5f, -.5f};
    enclosure.scale    = {.8f, 1.5f, 1.5f};
    auto& blocker      = scene.draws[2];
    blocker.position   = {-.6f, -.5f, -.5f};
    blocker.scale      = {.04f, .04f, .04f};
    return scene;
}

inline int wallTransfer(const ProbeVolume& volume) {
    // A red wall faces one side of the thin solid and a blue wall
    // faces the other. Check transfer across both receiver planes.
    float spill = 0, signal = 1;
    const Vec3 right{1, 0, 0}, left{-1, 0, 0};
    for (int y = -4; y <= 4; ++y)
        for (int z = -4; z <= 4; ++z) {
            const auto a = volume.lookup({-.025f, .1f * y, .1f * z}, left, left);
            const auto b = volume.lookup({.075f, .1f * y, .1f * z}, right, right);
            CHECK(a.covered && b.covered && a.weight > 0 && b.weight > 0);
            const auto l = a.light.total(), r = b.light.total();
            spill  = std::max({spill, l.z, r.x});
            signal = std::min({signal, l.x, r.z});
        }
    std::cout << "Thin solid  minimum same-side light " << signal << "  peak spill " << spill
              << '\n';
    CHECK(signal > .05f && spill < .01f);
    return 0;
}
}  // namespace test
