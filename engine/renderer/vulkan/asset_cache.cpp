#include "vulkan/asset_cache.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "assets/cook.h"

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

void addBounds(engine::ModelInfo& info, const Mesh& mesh, const engine::Mat4& world) {
    const auto center = engine::affine::point(world, mesh.center);
    const auto e      = mesh.extent;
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
    info.triangles += mesh.count / 3;
}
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
        slots[i] = static_cast<uint32_t>(gpu_.resident().images);
        images_.emplace(key, slots[i]);
    }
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
        engine::Draw draw{};
        draw.mesh       = merged != meshes_.end() ? merged->second : upload(part.geometry);
        auto& mat       = draw.material;
        mat.material_id = engine::MaterialId::create();
        if (draw.mesh.id) mat.texture = bind(part.maps, part.embedded, file->id, part.prepared);
        if (!mat.texture.id) {
            error_ = file->id + ", primitive " + std::to_string(unique.size()) +
                     (part.material_name.empty() ? "" : " (" + part.material_name + ")") + ": " +
                     error_;
            discardAfter(start);
            return {};
        }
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
        unique.push_back(draw);
    }
    CachedModel model;
    auto& draws = model.draws;
    for (const auto& node : parts.nodes) {
        if (node.camera.yfov) model.info.views.push_back({node.name, cameraAt(node)});
        const auto& light = node.light;
        if (light.intensity != engine::Vec3{}) {
            if (light.type == assets::Light::Type::point)
                model.info.points.push_back(
                    {engine::affine::origin(node.world), light.intensity, light.range});
            if (light.type == assets::Light::Type::spot) {
                const auto d = engine::affine::column(node.world, 2);
                model.info.spots.push_back({engine::affine::origin(node.world), light.intensity,
                                            light.range, d * (-1.f / std::hypot(d.x, d.y, d.z)),
                                            light.inner, light.outer});
            }
            if (light.type == assets::Light::Type::directional) {
                // The shader wants the direction *to* the light. glTF emits along -Z.
                const auto d = engine::affine::column(node.world, 2);
                model.info.directionals.push_back(
                    {d * (1.f / std::hypot(d.x, d.y, d.z)), light.intensity});
            }
        }
        for (uint32_t j = 0; j < node.count; ++j) {
            auto& draw = draws.emplace_back(unique[node.first + j]);
            addBounds(model.info, gpu_.mesh(draw.mesh), node.world);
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
