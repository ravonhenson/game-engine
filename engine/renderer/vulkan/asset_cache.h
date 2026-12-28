#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "assets/library.h"
#include "vulkan/resources.h"

namespace gpu {
// Lookups happen only on load. Rendering uses indices into Resources directly.
class AssetCache {
public:
    explicit AssetCache(Resources& resources, assets::Catalog catalog = {});
    engine::Mesh loadMesh(const char* path);
    bool setMesh(engine::Mesh& handle, const assets::Geometry& geometry);
    engine::Texture loadTexture(const char* path);
    engine::Texture whiteTexture() { return bind({}); }
    std::vector<engine::Draw> loadModel(const char* path);
    bool release();
    bool owns(engine::Mesh mesh, engine::Texture texture) const {
        const auto count = gpu_.resident();
        return mesh.generation == generation_ && texture.generation == generation_ && mesh.id &&
               mesh.id <= count.meshes && texture.id && texture.id <= count.texture_sets;
    }

private:
    Resources& gpu_;
    assets::Catalog catalog_;
    uint32_t generation_;
    std::map<std::string, engine::Mesh> meshes_;
    std::map<std::string, std::vector<engine::Draw>> models_;
    std::map<std::pair<std::string, VkFormat>, uint32_t> images_;
    std::map<ImageSlots, engine::Texture> textures_;

    engine::Mesh upload(const assets::Geometry& geometry);
    engine::Texture bind(const std::array<std::string, 4>& paths);
    bool discardAfter(engine::profile::ResidentAssets keep);
};
}  // namespace gpu
