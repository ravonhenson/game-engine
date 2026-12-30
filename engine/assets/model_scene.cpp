#include "assets/model_scene.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace assets {
namespace {
engine::Camera cameraAt(const assets::Node& node) {
    // glTF looks down local -Z. Extract direction after all parent transforms.
    const auto back  = engine::affine::column(node.world, 2);
    const auto& lens = node.camera;
    return {engine::affine::origin(node.world),
            std::atan2(-back.x, back.z),
            std::atan2(-back.y, std::hypot(back.x, back.z)),
            lens.znear,
            lens.zfar ? lens.zfar : std::max(engine::view_far, lens.znear * 1000.f),
            1.f / std::tan(lens.yfov * .5f)};
}
}  // namespace

engine::Draw surface(const Primitive& part) {
    engine::Draw draw;
    auto& mat              = draw.material;
    mat.material_id        = engine::MaterialId::create();
    mat.tint               = {part.base[0], part.base[1], part.base[2]};
    mat.emissive           = {part.emissive[0], part.emissive[1], part.emissive[2]};
    mat.unlit              = part.unlit;
    mat.alpha              = part.alpha;
    draw.cast_shadows      = part.alpha.mode != engine::AlphaMode::blend;
    mat.vertex_colors      = true;
    mat.metallic           = part.metallic;
    mat.roughness          = part.roughness;
    mat.normal_scale       = part.normalScale;
    mat.occlusion_strength = part.occlusionStrength;

    return draw;
}
void include_node(engine::ModelInfo& info, const Node& node) {
    if (node.camera.yfov) info.views.push_back({node.name, cameraAt(node)});
    const auto& light = node.light;
    if (light.intensity != engine::Vec3{}) {
        if (light.type == assets::Light::Type::point)
            info.points.push_back(
                {engine::affine::origin(node.world), light.intensity, light.range});
        if (light.type == assets::Light::Type::spot) {
            const auto d = engine::affine::column(node.world, 2);
            info.spots.push_back({engine::affine::origin(node.world), light.intensity, light.range,
                                  d * (-1.f / std::hypot(d.x, d.y, d.z)), light.inner,
                                  light.outer});
        }
        if (light.type == assets::Light::Type::directional) {
            // The shader wants the direction *to* the light. glTF emits along -Z.
            const auto d = engine::affine::column(node.world, 2);
            info.directionals.push_back({d * (1.f / std::hypot(d.x, d.y, d.z)), light.intensity});
        }
    }
}

void include_geometry(engine::ModelInfo& info, engine::Vec3 local_center, engine::Vec3 e,
                      uint32_t indices, const engine::Mat4& world) {
    const auto center = engine::affine::point(world, local_center);
    const auto extent = [&](int row) {
        return std::abs(world[row]) * e.x + std::abs(world[row + 4]) * e.y +
               std::abs(world[row + 8]) * e.z;
    };
    const engine::Vec3 half{extent(0), extent(1), extent(2)};
    const auto lo = center + half * -1.f, hi = center + half;
    if (!info.triangles) {
        info.min = lo;
        info.max = hi;
    } else {
        info.min = {std::min(lo.x, info.min.x), std::min(lo.y, info.min.y),
                    std::min(lo.z, info.min.z)};
        info.max = {std::max(hi.x, info.max.x), std::max(hi.y, info.max.y),
                    std::max(hi.z, info.max.z)};
    }
    info.triangles += indices / 3;
}

}  // namespace assets

namespace engine {
namespace {
void check(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}
}  // namespace
Mesh StaticScene::add_mesh(assets::Geometry mesh) {
    check(meshes.size() < UINT32_MAX, "Too many meshes");
    meshes.push_back(std::move(mesh));
    return {uint32_t(meshes.size()), 0, GeometryId::create()};
}
Texture StaticScene::add_texture(assets::PreparedMaps maps) {
    check(textures.size() < UINT32_MAX, "Too many textures");
    textures.emplace_back(std::move(maps));
    return {uint32_t(textures.size()), 0};
}
StaticScene StaticScene::from_model(assets::Model model, ModelInfo& info) {
    StaticScene scene;
    ModelInfo result;
    std::vector<Draw> primitives;
    struct Bound {
        Vec3 center, extent;
    };
    std::vector<Bound> bounds;
    for (auto& part : model.primitives) {
        auto d = assets::surface(part);
        for (size_t i = 0; i < part.maps.size(); ++i)
            check(part.maps[i].empty() && !part.embedded[i],
                  "Use prepare_model or a cooked model to obtain decoded images");
        const auto& g = part.geometry;
        check(!g.vertices.empty() && g.indices.size() <= UINT32_MAX, "Invalid imported geometry");
        const auto* p = g.vertices.front().position;
        Vec3 lo{p[0], p[1], p[2]}, hi = lo;
        for (const auto& v : g.vertices) {
            lo = {std::min(lo.x, v.position[0]), std::min(lo.y, v.position[1]),
                  std::min(lo.z, v.position[2])};
            hi = {std::max(hi.x, v.position[0]), std::max(hi.y, v.position[1]),
                  std::max(hi.z, v.position[2])};
        }
        bounds.push_back({(hi + lo) * .5f, (hi + lo * -1.f) * .5f});
        d.mesh             = scene.add_mesh(std::move(part.geometry));
        d.material.texture = scene.add_texture(std::move(part.prepared));
        primitives.push_back(d);
    }
    for (const auto& node : model.nodes) {
        check(uint64_t(node.first) + node.count <= primitives.size(),
              "Invalid node primitive range");
        assets::include_node(result, node);
        for (uint32_t j = 0; j < node.count; ++j) {
            const auto id  = node.first + j;
            Draw d         = primitives[id];
            d.object_id    = ObjectId::create();
            d.world_matrix = node.world;
            scene.draws.push_back(d);
            const auto& b = bounds[id];
            assets::include_geometry(result, b.center, b.extent,
                                     uint32_t(scene.meshes[id].indices.size()), node.world);
        }
    }
    info = std::move(result);
    return scene;
}
}  // namespace engine
