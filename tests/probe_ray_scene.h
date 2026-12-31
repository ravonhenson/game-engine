#pragma once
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
}  // namespace test
