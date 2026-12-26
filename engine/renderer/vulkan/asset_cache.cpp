#include "vulkan/asset_cache.h"

#include <atomic>
#include <filesystem>
#include <limits>
#include <stdexcept>

#include "assets/mesh.h"

namespace gpu {
namespace {
// Distinguish both scene changes and different engines, even at a reused address.
uint32_t nextGeneration() {
    static std::atomic<uint64_t> next{1};
    const auto value = next.fetch_add(1, std::memory_order_relaxed);
    if (value > std::numeric_limits<uint32_t>::max())
        throw std::overflow_error("asset generation exhausted");
    return static_cast<uint32_t>(value);
}

std::string source(const char* path) {
    if (!path || !*path) return {};
    std::error_code error;
    const auto resolved = std::filesystem::canonical(path, error);
    return error ? std::string{} : resolved.string();
}
}  // namespace

AssetCache::AssetCache(Resources& resources) : gpu_(resources), generation_(nextGeneration()) {}

engine::Mesh AssetCache::upload(const assets::Geometry& geometry) {
    if (gpu_.upload(geometry) != VK_SUCCESS) return {};
    return {static_cast<uint32_t>(gpu_.resident().meshes), generation_};
}

engine::Mesh AssetCache::loadMesh(const char* path) {
    const auto file = source(path);
    if (file.empty()) return {};
    if (auto it = meshes_.find(file); it != meshes_.end()) return it->second;
    assets::Geometry geometry;
    if (!assets::load_mesh(file.c_str(), geometry)) return {};
    auto mesh = upload(geometry);
    if (mesh.id) meshes_.emplace(file, mesh);
    return mesh;
}

engine::Texture AssetCache::bind(const std::array<std::string, 4>& paths) {
    ImageSlots slots{};
    for (size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].empty()) continue;
        const auto file = source(paths[i].c_str());
        if (file.empty()) return {};
        const auto format = i == 0 ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        const auto key    = std::pair{file, format};
        if (auto it = images_.find(key); it != images_.end()) {
            slots[i] = it->second;
            continue;
        }
        platform::Pixels pixels;
        if (!platform::load_image(file.c_str(), pixels, i != 0) ||
            gpu_.upload(pixels, format) != VK_SUCCESS)
            return {};
        slots[i] = static_cast<uint32_t>(gpu_.resident().images);
        images_.emplace(key, slots[i]);
    }
    if (auto it = textures_.find(slots); it != textures_.end()) return it->second;
    if (gpu_.bindTexture(slots) != VK_SUCCESS) return {};
    engine::Texture texture{static_cast<uint32_t>(gpu_.resident().texture_sets), generation_};
    textures_.emplace(slots, texture);
    return texture;
}

// Failed imports own only the suffix they appended. Earlier images and sets
// may also appear in the failed model and must remain usable.
bool AssetCache::discardAfter(engine::profile::ResidentAssets keep) {
    if (gpu_.discardAfter(keep) != VK_SUCCESS) return false;
    std::erase_if(textures_,
                  [&](const auto& entry) { return entry.second.id > keep.texture_sets; });
    std::erase_if(images_, [&](const auto& entry) { return entry.second > keep.images; });
    return true;
}

engine::Texture AssetCache::loadTexture(const char* path) {
    if (!path || !*path) return {};
    const auto start   = gpu_.resident();
    const auto texture = bind({path, {}, {}, {}});
    if (!texture.id) discardAfter(start);
    return texture;
}

std::vector<engine::Draw> AssetCache::loadModel(const char* path) {
    const auto file = source(path);
    if (file.empty()) return {};
    if (auto it = models_.find(file); it != models_.end()) return it->second;
    std::vector<assets::Primitive> parts;
    if (!assets::load_model(file.c_str(), parts)) return {};

    // load_mesh merges primitives, so only a single-primitive model has identical geometry.
    const auto merged = parts.size() == 1 ? meshes_.find(file) : meshes_.end();
    const auto start  = gpu_.resident();
    std::vector<engine::Draw> draws;
    draws.reserve(parts.size());
    for (const auto& part : parts) {
        engine::Draw draw{};
        draw.mesh = merged != meshes_.end() ? merged->second : upload(part.geometry);
        auto& mat = draw.material;
        if (draw.mesh.id) mat.texture = bind(part.maps);
        if (!mat.texture.id) {
            discardAfter(start);
            return {};
        }
        mat.tint               = {part.base[0], part.base[1], part.base[2]};
        mat.metallic           = part.metallic;
        mat.roughness          = part.roughness;
        mat.normal_scale       = part.normalScale;
        mat.occlusion_strength = part.occlusionStrength;
        draws.push_back(draw);
    }
    if (draws.size() == 1) meshes_.emplace(file, draws.front().mesh);
    models_.emplace(file, draws);
    return draws;
}

bool AssetCache::release() {
    if (gpu_.resident() == engine::profile::ResidentAssets{}) return true;
    if (vkQueueWaitIdle(gpu_.queue) != VK_SUCCESS || !discardAfter({})) return false;
    meshes_.clear();
    models_.clear();
    generation_ = nextGeneration();
    return true;
}
}  // namespace gpu
