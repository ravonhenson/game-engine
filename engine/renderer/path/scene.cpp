#include <unordered_map>

#include "world.h"

namespace engine::trace::detail {
namespace {
void note(Stats& stats, const std::string& text) {
    if (std::find(stats.notes.begin(), stats.notes.end(), text) == stats.notes.end())
        stats.notes.push_back(text);
}
void validate(const Material& m) {
    require(m.alpha.valid() && positive(m.tint) && positive(m.emissive) &&
                std::isfinite(m.tiling) && std::isfinite(m.normal_scale) && m.emission >= 0 &&
                std::isfinite(m.emission) && std::isfinite(m.roughness) &&
                std::isfinite(m.metallic),
            "Invalid reference material");
    require(!m.effect || !m.effect->slot,
            "Custom surface effects are unsupported in the path tracer");
}
Bounds transformed(const Bounds& b, const Mat4& m) {
    Bounds out;
    for (unsigned i = 0; i < 8; ++i)
        out.add(affine::point(
            m, {i & 1 ? b.lo.x : b.hi.x, i & 2 ? b.lo.y : b.hi.y, i & 4 ? b.lo.z : b.hi.z}));
    return out;
}
}  // namespace

World::World(Scene&& scene, Stats& stats) : environment(scene.panorama) {
    scene.panorama = {};
    meshes.reserve(scene.meshes.size());
    for (auto& mesh : scene.meshes)
        meshes.emplace_back(std::move(mesh), stats);
    std::vector<Maps> sets(1);
    std::vector<std::shared_ptr<const assets::PreparedImage>> sources;
    std::unordered_map<const assets::PreparedImage*, const Map*> converted;
    for (const auto& images : scene.textures) {
        Maps set{};
        for (size_t i = 0; i < images.size(); ++i) {
            if (!images[i]) continue;
            const auto& t = images[i]->texture;
            require(t.use == assets::texture_use(i),
                    "Incorrect texture color space or material slot");
            if (i == 3) {
                note(stats, "Baked occlusion maps are omitted. Visibility is evaluated with rays.");
                continue;
            }
            auto& entry = converted[images[i].get()];
            if (!entry) {
                require(t.valid(), "Invalid texture mip chain");
                auto decoded    = std::make_unique<Map>();
                decoded->width  = t.width;
                decoded->height = t.height;
                decoded->srgb   = t.use == assets::TextureUse::color;
                decoded->xy     = t.encoding == assets::Encoding::bc5;
                sources.push_back(images[i]);
                entry = decoded.get();
                maps.push_back(std::move(decoded));
            }
            set[i] = entry;
        }
        sets.push_back(set);
    }
    // Drop each imported mip chain as soon as its finest level is ready.
    // This keeps large cooked scenes from retaining two complete texture sets.
    converted.clear();
    scene.textures.clear();
    for (size_t i = 0; i < sources.size(); ++i) {
        maps[i]->rgba = assets::base_pixels(sources[i]->texture);
        stats.texture_bytes += maps[i]->rgba.size();
        sources[i].reset();
    }
    stats.textures = maps.size();
    if (!maps.empty())
        note(stats,
             "Maps use bilinear sampling at the finest mip. Raster LOD and anisotropic filtering "
             "can differ.");
    std::vector<Bounds> boxes;
    std::vector<Instance> placements;
    require(scene.draws.size() < UINT32_MAX, "Too many source draws");
    for (uint32_t index = 0; index < scene.draws.size(); ++index) {
        const auto& d = scene.draws[index];
        require(!d.lod, "Select an explicit static mesh before tracing a draw with LOD");
        const auto& mat = d.material;
        validate(mat);
        require(!d.mesh.generation && d.mesh.id && d.mesh.id <= meshes.size(),
                "Invalid reference mesh handle");
        require(!mat.texture.generation && mat.texture.id < sets.size(),
                "Invalid reference texture handle");
        const auto& mesh = meshes[d.mesh.id - 1];
        if (mesh.triangles.empty()) continue;
        const auto m   = d.matrix();
        const auto inv = affine::inverse(m);
        require(inv && m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1,
                "Expected a finite invertible affine transform");
        const float det =
            dot(affine::column(m, 0), cross(affine::column(m, 1), affine::column(m, 2)));
        boxes.push_back(transformed(mesh.hierarchy.nodes[0].box, m));
        placements.push_back({&mesh, m, *inv, mat, sets[mat.texture.id], d.cast_shadows,
                              det < 0 ? -1.f : 1.f, index, d.object_id, d.ray_mask,
                              d.ray_face_normal});
        stats.triangles += mesh.triangles.size();
        if (mat.alpha.mode == AlphaMode::blend)
            note(stats,
                 "Blended surfaces use stochastic opacity. Refraction and absorption volumes are "
                 "unsupported.");
        if (mat.unlit)
            note(stats,
                 "Unlit materials are visible to camera rays only as color and do not illuminate "
                 "other surfaces.");
    }
    const auto order = top.build(boxes);
    stats.nodes += top.nodes.size();
    for (auto id : order) {
        auto& obj          = instances.emplace_back(placements[id]);
        const auto& m      = obj.material;
        const float weight = luminance(m.emissive + m.tint * m.emission);
        if (m.unlit || weight <= 0) continue;
        const auto& tris = obj.mesh->triangles;
        require(emitters.size() + tris.size() < UINT32_MAX, "Too many emissive triangles");
        obj.emitter = uint32_t(emitters.size());
        for (uint32_t t = 0; t < tris.size(); ++t) {
            const auto& tri  = tris[t];
            const float area = .5f * length(cross(affine::vector(obj.world, tri.b - tri.a),
                                                  affine::vector(obj.world, tri.c - tri.a)));
            require(area > 0 && std::isfinite(area) && std::isfinite(weight),
                    "Invalid emitter area or radiance");
            lights.add(double(area) * weight);
            emitters.push_back({uint32_t(instances.size() - 1), t, area});
        }
    }
    stats.light_triangles = emitters.size();
    stats.instances       = instances.size();
}

}  // namespace engine::trace::detail
