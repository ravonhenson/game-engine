#include "vulkan/asset_cache.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "assets/cook.h"
#include "assets/model_scene.h"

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

}  // namespace

AssetCache::AssetCache(Resources& resources, assets::Catalog catalog)
    : gpu_(resources), catalog_(std::move(catalog)), generation_(nextGeneration()) {}

std::optional<assets::Source> AssetCache::resolve(const char* path) {
    error_.clear();
    const auto file = catalog_.resolve(path ? path : "");
    if (!file)
        error_ = std::string(path && *path ? path : "(empty path)") +
                 ": file missing or outside the asset root";
    return file;
}

engine::Mesh AssetCache::upload(const assets::Geometry& geometry) {
    const auto result = gpu_.upload(geometry);
    if (result != VK_SUCCESS) {
        error_ = "mesh upload failed (Vulkan " + std::to_string(result) + ")";
        return {};
    }
    return gpu_.handle(static_cast<uint32_t>(gpu_.resident().meshes), generation_);
}

bool AssetCache::setMesh(engine::Mesh& handle, const assets::Geometry& geometry) {
    if (handle.id && (!owns(handle) || !gpu_.mesh(handle).generated)) return false;
    const bool reuse = !handle.id && !gpu_.vacant.empty();
    const auto place = reuse ? gpu_.vacant.back() : handle.id;
    if (gpu_.upload(geometry, true, place) != VK_SUCCESS) return false;
    if (reuse) gpu_.vacant.pop_back();
    if (!handle.id)
        handle =
            gpu_.handle(reuse ? place : static_cast<uint32_t>(gpu_.resident().meshes), generation_);
    return true;
}
bool AssetCache::releaseMesh(engine::Mesh& handle) {
    if (!owns(handle) || !gpu_.mesh(handle).generated) return false;
    gpu_.releaseMesh(handle.id);
    handle = {};
    return true;
}

engine::Mesh AssetCache::loadMesh(const char* path) {
    const auto file = resolve(path);
    if (!file) return {};
    if (auto it = meshes_.find(file->id); it != meshes_.end()) return it->second;
    assets::Geometry geometry;
    if (!assets::load_mesh(file->filename.c_str(), geometry, &error_, &catalog_)) return {};
    auto mesh = upload(geometry);
    if (mesh.id)
        meshes_.emplace(file->id, mesh);
    else
        error_ = file->id + ": " + error_;
    return mesh;
}

engine::Texture AssetCache::bind(const assets::TexturePaths& paths,
                                 const assets::EmbeddedMaps& embedded, const std::string& model,
                                 const assets::PreparedMaps& prepared) {
    ImageSlots slots{};
    for (size_t i = 0; i < paths.size(); ++i) {
        const auto& image = embedded[i];
        const auto& ready = prepared[i];
        std::optional<assets::Source> file;
        if (!image && !ready) {
            if (paths[i].empty()) continue;
            file = catalog_.identify(paths[i]);
            if (!file) {
                error_ = std::string(assets::map_names[i]) +
                         " image missing or outside the asset root: " + paths[i];
                return {};
            }
        }
        const auto use = assets::texture_use(i);
        std::optional<size_t> index;
        if (image) index = image->index;
        if (ready) index = ready->index;
        const auto key = std::tuple{file ? file->id : model, index, use};
        if (auto it = images_.find(key); it != images_.end()) {
            slots[i] = it->second;
            continue;
        }
        const auto label = file ? file->id : "embedded image " + std::to_string(*index);
        std::shared_ptr<const assets::TextureData> pixels;
        if (ready) {
            pixels = std::shared_ptr<const assets::TextureData>(ready, &ready->texture);
        } else {
            auto decoded = std::make_shared<assets::TextureData>();
            const bool ok =
                image ? assets::read_texture(*image, use, false, *decoded, error_)
                      : assets::read_texture(file->filename, use, false, *decoded, error_);
            if (!ok) {
                error_ = std::string(assets::map_names[i]) + ": " + error_;
                return {};
            }
            pixels = std::move(decoded);
        }
        slots[i] = uploadImage(pixels, label);
        if (!slots[i]) return {};
        images_.emplace(key, slots[i]);
    }
    return bindSlots(slots);
}
uint32_t AssetCache::uploadImage(const std::shared_ptr<const assets::TextureData>& pixels,
                                 const std::string& label) {
    if (const auto result = gpu_.upload(pixels); result != VK_SUCCESS) {
        if (gpu_.rejectedBytes) {
            const auto& memory = gpu_.textureMemory;
            error_             = label + ": texture budget exceeded, requires " +
                     std::to_string(gpu_.rejectedBytes) + " bytes with " +
                     std::to_string(memory.budget - memory.bytes) + " available";
            return {};
        }
        error_ = label + ": texture upload failed (Vulkan " + std::to_string(result) + ")";
        return {};
    }
    return static_cast<uint32_t>(gpu_.resident().images);
}

std::vector<engine::Draw> AssetCache::uploadScene(const engine::StaticScene& scene) {
    error_.clear();
    // Scene-local indices are one-based. Only a texture slot may be zero.
    // Validate references before allocating anything on the device.
    if (scene.draws.empty() || scene.meshes.size() > UINT32_MAX ||
        scene.textures.size() > UINT32_MAX) {
        error_ = "Expected a nonempty prepared scene with 32-bit resource indices";
        return {};
    }
    for (const auto& d : scene.draws) {
        if (!d.mesh.id || d.mesh.id > scene.meshes.size() || d.mesh.generation || d.lod ||
            d.material.texture.generation || d.material.texture.id > scene.textures.size()) {
            error_ = "Expected scene-local handles and a fixed mesh per draw";
            return {};
        }
    }
    for (const auto& mesh : scene.meshes) {
        if (mesh.vertices.empty() || mesh.vertices.size() > UINT32_MAX || mesh.indices.empty() ||
            mesh.indices.size() > UINT32_MAX || mesh.indices.size() % 3 ||
            std::ranges::any_of(mesh.indices,
                                [&](uint32_t i) { return i >= mesh.vertices.size(); })) {
            error_ = "Invalid prepared mesh indices";
            return {};
        }
        for (const auto& v : mesh.vertices) {
            if (!std::ranges::all_of(v.position, [](float x) { return std::isfinite(x); })) {
                error_ = "Nonfinite prepared mesh position";
                return {};
            }
        }
    }
    const auto start = gpu_.resident();
    auto result      = scene.draws;
    std::vector<engine::Mesh> meshes(scene.meshes.size() + 1);
    std::vector<engine::Texture> textures(scene.textures.size() + 1);
    // Prepared image indices are local to their original import. Shared
    // ownership, not an index, determines reuse within a composed snapshot.
    std::map<const assets::PreparedImage*, uint32_t> uploaded;
    for (auto& draw : result) {
        auto& mesh = meshes[draw.mesh.id];
        if (!mesh.id) mesh = upload(scene.meshes[draw.mesh.id - 1]);
        if (!mesh.id) {
            discardAfter(start);
            return {};
        }
        draw.mesh    = mesh;
        auto& handle = draw.material.texture;
        auto& tex    = textures[handle.id];
        if (!tex.id) {
            ImageSlots slots{};
            if (handle.id) {
                const auto& maps = scene.textures[handle.id - 1];
                for (size_t i = 0; i < maps.size(); ++i) {
                    const auto& image = maps[i];
                    if (!image) continue;
                    if (image->texture.use != assets::texture_use(i) || !image->texture.valid()) {
                        error_ = "Invalid prepared image for " + std::string(assets::map_names[i]);
                        discardAfter(start);
                        return {};
                    }
                    auto& id = uploaded[image.get()];
                    if (!id) {
                        const std::shared_ptr<const assets::TextureData> pixels(image,
                                                                                &image->texture);
                        id = uploadImage(pixels, assets::map_names[i]);
                        if (!id) {
                            discardAfter(start);
                            return {};
                        }
                    }
                    slots[i] = id;
                }
            }
            tex = bindSlots(slots);
            if (!tex.id) {
                discardAfter(start);
                return {};
            }
        }
        handle      = tex;
        draw.motion = {};
    }
    return result;
}

engine::Texture AssetCache::bindSlots(const ImageSlots& slots) {
    if (auto it = textures_.find(slots); it != textures_.end()) return it->second;
    if (const auto result = gpu_.bindTexture(slots); result != VK_SUCCESS) {
        error_ = "cannot bind material, check texture set capacity (Vulkan " +
                 std::to_string(result) + ")";
        return {};
    }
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
    const auto file = resolve(path);
    if (!file) return {};
    const auto start   = gpu_.resident();
    const auto texture = bind({file->filename, {}, {}, {}});
    if (!texture.id) discardAfter(start);
    return texture;
}

std::vector<engine::Draw> AssetCache::CachedModel::instantiate(engine::ModelInfo* out) const {
    if (out) {
        *out = info;
        for (auto& light : out->points)
            light.light_id = engine::LightId::create();
        for (auto& light : out->spots)
            light.light_id = engine::LightId::create();
        for (auto& light : out->directionals)
            light.light_id = engine::LightId::create();
    }
    auto result = draws;
    for (auto& draw : result)
        draw.object_id = engine::ObjectId::create();
    return result;
}

std::vector<engine::Draw> AssetCache::loadModel(const char* path, engine::ModelInfo* info) {
    const auto file = resolve(path);
    if (!file) return {};
    if (auto it = models_.find(file->id); it != models_.end()) return it->second.instantiate(info);
    assets::Model parts;
    if (!assets::load_model(file->filename.c_str(), parts, &error_, &catalog_)) return {};

    // Flattened geometry is identical only for a single untransformed instance.
    const bool shared = parts.single_identity();
    const auto merged = shared ? meshes_.find(file->id) : meshes_.end();
    const auto start  = gpu_.resident();
    std::vector<engine::Draw> unique;
    unique.reserve(parts.size());
    for (const auto& part : parts) {
        auto draw = assets::surface(part);
        draw.mesh = merged != meshes_.end() ? merged->second : upload(part.geometry);
        auto& mat = draw.material;
        if (draw.mesh.id) mat.texture = bind(part.maps, part.embedded, file->id, part.prepared);
        if (!mat.texture.id) {
            error_ = file->id + ", primitive " + std::to_string(unique.size()) +
                     (part.material_name.empty() ? "" : " (" + part.material_name + ")") + ": " +
                     error_;
            discardAfter(start);
            return {};
        }
        unique.push_back(draw);
    }
    CachedModel model;
    auto& draws = model.draws;
    for (const auto& node : parts.nodes) {
        assets::include_node(model.info, node);
        for (uint32_t j = 0; j < node.count; ++j) {
            auto& draw       = draws.emplace_back(unique[node.first + j]);
            const auto& mesh = gpu_.mesh(draw.mesh);
            assets::include_geometry(model.info, mesh.center, mesh.extent, mesh.count, node.world);
            if (node.world != engine::affine::identity) draw.world_matrix = node.world;
        }
    }
    if (shared) meshes_.emplace(file->id, draws.front().mesh);
    return models_.emplace(file->id, std::move(model)).first->second.instantiate(info);
}

bool AssetCache::release() {
    if (gpu_.resident() == engine::profile::ResidentAssets{}) return true;  // Nor any retired
    if (vkQueueWaitIdle(gpu_.queue) != VK_SUCCESS || !discardAfter({})) return false;
    meshes_.clear();
    models_.clear();
    generation_ = nextGeneration();
    return true;
}
}  // namespace gpu
