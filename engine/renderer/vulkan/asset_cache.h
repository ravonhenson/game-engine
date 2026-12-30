#pragma once

#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "assets/library.h"
#include "engine/engine.h"
#include "vulkan/resources.h"

namespace gpu {
// Lookups happen only on load. Rendering uses indices into Resources directly.
class AssetCache {
public:
    explicit AssetCache(Resources& resources, assets::Catalog catalog = {});
    engine::Mesh loadMesh(const char* path);
    bool setMesh(engine::Mesh& handle, const assets::Geometry& geometry);
    bool releaseMesh(engine::Mesh& handle);
    engine::Texture loadTexture(const char* path);
    engine::Texture whiteTexture() { return bind({}); }
    std::vector<engine::Draw> loadModel(const char* path, engine::ModelInfo* info = nullptr);
    std::vector<engine::Draw> uploadScene(const engine::StaticScene& scene);
    bool release();
    const std::string& error() const { return error_; }
    bool owns(engine::Mesh mesh, engine::Texture texture) const {
        const auto count = gpu_.resident();
        return owns(mesh) && texture.generation == generation_ && texture.id &&
               texture.id <= count.texture_sets;
    }

private:
    bool owns(engine::Mesh mesh) const {
        return mesh.generation == generation_ && gpu_.holds(mesh.id) &&
               gpu_.mesh(mesh).geometry_id == mesh.geometry_id;
    }
    Resources& gpu_;
    assets::Catalog catalog_;
    std::string error_;
    std::optional<assets::Source> resolve(const char* path);
    uint32_t generation_;
    std::map<std::string, engine::Mesh> meshes_;
    struct CachedModel {
        std::vector<engine::Draw> draws;
        engine::ModelInfo info;
        std::vector<engine::Draw> instantiate(engine::ModelInfo* out) const;
    };
    std::map<std::string, CachedModel> models_;
    // External file or owning model ID, optional glTF image index, color space.
    std::map<std::tuple<std::string, std::optional<size_t>, assets::TextureUse>, uint32_t> images_;
    std::map<ImageSlots, engine::Texture> textures_;

    engine::Mesh upload(const assets::Geometry& geometry);
    engine::Texture bind(const assets::TexturePaths& paths,
                         const assets::EmbeddedMaps& embedded = {}, const std::string& model = {},
                         const assets::PreparedMaps& prepared = {});
    engine::Texture bindSlots(const ImageSlots& slots);
    uint32_t uploadImage(const std::shared_ptr<const assets::TextureData>& pixels,
                         const std::string& label);
    bool discardAfter(engine::profile::ResidentAssets keep);
};
}  // namespace gpu
