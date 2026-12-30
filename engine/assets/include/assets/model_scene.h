#pragma once
#include "assets/mesh.h"
#include "assets/panorama.h"
#include "engine/model_info.h"

namespace assets {
// Translate an imported primitive once for both raster and ray-based rendering.
// Mesh and texture handles belong to the consumer and are assigned afterwards.
engine::Draw surface(const Primitive& part);
void include_node(engine::ModelInfo& info, const Node& node);
void include_geometry(engine::ModelInfo& info, engine::Vec3 local_center, engine::Vec3 extent,
                      uint32_t indices, const engine::Mat4& world);
}  // namespace assets

namespace engine {
// An owned, static scene. Mesh and texture handles here are local to this data,
// never device handles. Texture zero supplies the neutral material defaults.
struct StaticScene {
    std::vector<assets::Geometry> meshes;
    std::vector<assets::PreparedMaps> textures;
    std::vector<Draw> draws;
    assets::Panorama panorama;  // Empty selects the analytic sky.

    Mesh add_mesh(assets::Geometry geometry);
    Texture add_texture(assets::PreparedMaps maps);
    // Accepts cooked or prepared images. Instances share a primitive's mesh.
    static StaticScene from_model(assets::Model model, ModelInfo& info);
};
}  // namespace engine
