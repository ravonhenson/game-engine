#include <algorithm>
#include <bit>
#include <functional>

#include "engine/affine.h"
#include "vulkan/geometry.h"

namespace gpu {
namespace {
using Word = MotionWord;
Word floats(engine::Vec3 v, float w = 0) {
    return std::bit_cast<Word>(std::array{v.x, v.y, v.z, w});
}
using Record = std::array<Word, 4>;
static_assert(sizeof(Record) == sizeof(MaterialData));
uint32_t hash(const Record& data) {
    uint32_t value = 2166136261u;
    for (const auto& word : data)
        for (auto bits : word)
            value = (value ^ bits) * 16777619u;
    return value ^ (value >> 16);
}
}  // namespace

// Addresses in this table are 16-byte words. Row zero is a real object.
//   rows: 4 transform, 1 mesh/material/identity/history, 1 range/flags, 1 LOD
//   unique meshes: indexed draw parameters, local center, local half-extents
//   unique materials: the same four words used by direct draws
//   model bounds, walls, population permutation, references, tasks, motion
// Keeping the table in one binding leaves room for poses on four-SSBO devices.
VkResult GeometryFrame::build(Resources& r, const Pipelines& pipelines,
                              const engine::InstanceScene& scene,
                              std::span<const engine::Draw> draws, const engine::Lighting& lighting,
                              const engine::Camera& camera, Params& view,
                              std::span<const Word> motion) {
    const auto n        = uint32_t(scene.instances.size());
    const auto models   = n ? uint32_t(scene.models.size()) : 0u;
    const auto walls    = scene.submission == engine::Submission::GpuOcclusion && n
                              ? uint32_t(scene.occluders.size())
                              : 0u;
    const auto splits   = sunCount_ + localCount_;
    const auto limit    = r.maxStorageBytes / sizeof(Word);
    const auto ordinary = draws.size() + std::ranges::count_if(draws, [](const auto& d) {
                              return d.lod.has_value();
                          });
    const auto total    = ordinary + 2ull * models;
    if (total * 7 + models + 2ull * walls + (n + 3ull) / 4 + motion.size() > limit ||
        selectionCount(ordinary, n, splits) > r.maxStorageBytes / 8)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    rows_               = uint32_t(ordinary);
    view.counts         = {rows_, n, walls, sunCount_};
    stats_.ordinary     = uint32_t(draws.size());
    stats_.instances    = n;
    const auto forward  = engine::camera_basis(camera.yaw, camera.pitch).forward;
    const auto describe = [&](const engine::Draw& d, engine::Mesh mesh, bool actor) {
        auto effect = d.material.effect.value_or(lighting.effect).slot;
        if (!pipelines.effects[effect].surface) effect = 0;
        const auto& g      = r.mesh(mesh);
        const bool custom  = !pipelines.standardCoverage(d, lighting);
        const bool indexed = !textures_.empty() && !custom;
        const auto texture = d.material.texture.id;
        const State state{
            g.page->buffer.handle,
            indexed ? textures_[(texture - 1) / texturePageWidth]->set : r.texture(texture),
            effect,
            d.material.alpha.mode == engine::AlphaMode::mask,
            d.material.alpha.mode == engine::AlphaMode::blend,
            custom,
            indexed};

        return Description{
            state, mesh, g.revision,
            r.material(d.material, effect, actor,
                       effect == 0 || pipelines.effects[effect].program.emissive_parameters),
            d.cast_shadows};
    };

    // A fixed topology is common for imported levels. Check actual handles,
    // revisions, descriptors and material values: pointer identity and object
    // IDs alone say nothing about a borrowed span's current contents.
    const bool separateMasks = prepass_ && (!reuseDepth_ || motion.empty());
    const bool cacheable     = !n && ordinary == draws.size();
    auto reuse               = [&] {
        if (!cacheable || !cacheValid_ || cache_.size() != ordinary || splits != cachedSplits_ ||
            separateMasks != cachedMasks_ || (!transparent_.empty() && forward != cachedForward_))
            return false;
        for (uint32_t i = 0; i < ordinary; ++i) {
            const auto& d = draws[i];
            if (cache_[i] != describe(d, d.mesh, false)) return false;
            const auto matrix = std::bit_cast<Record>(d.matrix());
            const auto row    = 7 * i;
            if (cache_[i].state.blend &&
                !std::equal(matrix.begin(), matrix.end(), words_.begin() + row))
                return false;
            std::ranges::copy(matrix, words_.begin() + row);
            words_[row + 4][2] = d.object_id.value;
        }
        return true;
    };
    if (reuse()) {
        if (historyBase_ + motion.size() > limit) return VK_ERROR_FEATURE_NOT_PRESENT;
        stats_.meshes        = cachedMeshes_;
        stats_.materials     = cachedMaterials_;
        stats_.pages         = uint32_t(pages_.size());
        stats_.reused_groups = true;
        words_.resize(historyBase_);
        words_.insert(words_.end(), motion.begin(), motion.end());
        return VK_SUCCESS;
    }
    cacheValid_ = false;
    cache_.clear();
    views_ = {};
    words_.clear();
    words_.resize(7 * total);
    materials_.assign(std::bit_ceil(2 * total), 0);
    meshes_.assign(r.resident().meshes, 0);
    pages_.clear();
    opaque_.clear();
    transparent_.clear();
    casters_.clear();
    tasks_.clear();
    counts_.assign(models, 0);
    groups_.resize(models);
    for (const auto& inst : scene.instances)
        ++counts_[inst.model];
    uint32_t base = 0;
    for (uint32_t i = 0; i < models; ++i) {
        groups_[i] = base;
        base += counts_[i];
    }
    auto address  = [&] { return uint32_t(words_.size()); };
    auto geometry = [&](engine::Mesh handle) {
        auto& offset = meshes_[handle.id - 1];
        if (!offset) {
            const auto& mesh = r.mesh(handle);
            offset           = address();
            words_.push_back({mesh.count, mesh.firstIndex(), uint32_t(mesh.baseVertex()),
                              mesh.geometry_id.value});
            words_.push_back(floats(mesh.center));
            words_.push_back(floats(mesh.extent));
            if (std::ranges::find(pages_, mesh.page->buffer.handle) == pages_.end())
                pages_.push_back(mesh.page->buffer.handle);
            ++stats_.meshes;
        }
        return offset;
    };
    auto material = [&](MaterialData data) {
        data.material = 0;  // Application IDs stay with the object.
        // Application IDs may be absent or shared between differently tinted draws.
        const auto record = std::bit_cast<Record>(data);
        const auto mask   = uint32_t(materials_.size() - 1);
        auto key          = hash(record) & mask;
        while (const auto pos = materials_[key]) {
            if (std::equal(record.begin(), record.end(), words_.begin() + pos)) return pos;
            key = (key + 1) & mask;
        }
        ++stats_.materials;
        materials_[key] = address();
        words_.insert(words_.end(), record.begin(), record.end());
        return materials_[key];
    };
    uint32_t ordinal = 0;
    auto add         = [&](const engine::Draw& d, engine::Mesh mesh, const engine::Mat4& transform,
                   Word lod, uint32_t source, bool actor, bool farLod) {
        const auto row   = 7 * ordinal;
        const auto first = actor ? rows_ + groups_[source] + uint32_t(farLod) * n : ordinal;
        const auto index = actor ? rows_ : ordinal;
        ++ordinal;
        const auto binding = describe(d, mesh, actor);
        const auto& state  = binding.state;
        if (cacheable) cache_.push_back(binding);
        const auto matrix = std::bit_cast<Record>(transform);
        std::ranges::copy(matrix, words_.begin() + row);
        const uint32_t flags = uint32_t(farLod) | uint32_t(state.custom) << 1;
        auto geom            = geometry(mesh);
        auto mat             = material(binding.material);
        words_[row + 4] = {geom, mat, d.object_id.value, actor ? uint32_t(draws.size()) : source};
        words_[row + 5] = {actor ? groups_[source] : 0u, actor ? counts_[source] : 0u, flags,
                           d.material.material_id.value};
        words_[row + 6] = lod;
        if (actor && !counts_[source]) return;
        Candidate item{state, row, first, index, actor, farLod, 0};
        if (state.blend) {
            item.depth =
                engine::dot(engine::affine::point(transform, r.mesh(mesh).center), forward);
            transparent_.push_back(item);
        } else
            opaque_.push_back(item);
        if (splits && d.cast_shadows && (!actor || farLod)) {
            // Opaque shadow draws need neither the surface effect nor a texture.
            item.state.effect = 0;
            item.state.blend = item.state.custom = false;
            if (!state.masked) {
                item.state.texture = VK_NULL_HANDLE;
                item.state.indexed = false;
            }
            casters_.push_back(item);
        }
    };
    for (uint32_t i = 0; i < draws.size(); ++i) {
        const auto& d        = draws[i];
        const auto transform = d.matrix();
        const auto lod = d.lod ? floats(engine::affine::point(transform, r.mesh(d.mesh).center),
                                        d.lod->distance * d.lod->distance)
                               : floats({}, -1);
        add(d, d.mesh, transform, lod, i, false, false);
        if (d.lod) add(d, d.lod->mesh, transform, lod, i, false, true);
    }
    for (uint32_t i = 0; i < models; ++i) {
        const auto& m = scene.models[i];
        add(m.near_mesh, m.near_mesh.mesh, m.near_mesh.matrix(), {}, i, true, false);
        add(m.far_mesh, m.far_mesh.mesh, m.far_mesh.matrix(), {}, i, true, true);
    }
    stats_.pages    = uint32_t(pages_.size());
    view.offsets[0] = address();
    for (uint32_t i = 0; i < models; ++i) {
        const auto& m = scene.models[i];
        words_.push_back(floats({m.center_y, m.radius, m.lod_distance * m.lod_distance}));
    }
    view.offsets[1] = address();
    for (uint32_t i = 0; i < walls; ++i) {
        const auto& w = scene.occluders[i];
        words_.push_back(floats({w.min_x, w.min_y, w.max_x}, w.max_y));
        words_.push_back(floats({w.z, 0, 0}));
    }
    // Group original indices once. Visibility and LOD are entirely GPU decisions.
    const auto sources = address();
    words_.resize(sources + (n + 3) / 4);
    for (uint32_t i = 0; i < n; ++i) {
        const auto pos                     = groups_[scene.instances[i].model]++;
        words_[sources + pos / 4][pos % 4] = i;
    }
    std::stable_sort(transparent_.begin(), transparent_.end(),
                     [](const auto& a, const auto& b) { return a.depth > b.depth; });
    std::ranges::sort(casters_, [](const Candidate& a, const Candidate& b) {
        if (a.actor != b.actor) return a.actor < b.actor;
        if (a.state.page != b.state.page) return std::less{}(a.state.page, b.state.page);
        return std::less{}(a.state.texture, b.state.texture);
    });
    const auto refs = address();
    for (uint32_t v = 0; v <= splits; ++v) {
        const auto viewBase = v ? uint32_t(selectionCount(rows_, n, v - 1)) : 0u;
        auto& range         = views_[v];
        range.first         = uint32_t(tasks_.size());
        auto push           = [&](const Candidate& item) {
            auto state = item.state;
            // Color and fused motion already handle alpha per material.
            if (!v && !separateMasks) state.masked = false;
            if (tasks_.size() == range.first || item.actor || tasks_.back().actor ||
                tasks_.back().count == 128 || tasks_.back().state != state)
                tasks_.push_back({state, address() - refs, 0, item.actor, item.farLod});
            ++tasks_.back().count;
            const auto bit   = v ? 1u << v : (item.actor && item.farLod ? (1u << 31) : 1u);
            const auto first = item.first - (v && item.actor ? n : 0u);
            words_.push_back({item.row, viewBase + first, item.index, bit});
        };
        if (v) {
            for (const auto& item : casters_)
                push(item);
        } else {
            for (const auto& item : opaque_)
                push(item);
            for (const auto& item : transparent_)
                push(item);
            late.tasks    = uint32_t(tasks_.size());
            late.commands = address() - refs;
        }
        range.end = uint32_t(tasks_.size());
    }
    early.tasks    = uint32_t(tasks_.size());
    early.commands = address() - refs;
    taskBase_      = address();
    for (const auto& task : tasks_)
        words_.push_back({refs + task.first, task.count, task.first, task.actor ? sources : 0u});
    cachedMasks_     = separateMasks;
    cachedSplits_    = splits;
    cachedMeshes_    = stats_.meshes;
    cachedMaterials_ = stats_.materials;
    cachedForward_   = forward;
    historyBase_     = address();
    if (words_.size() + motion.size() > limit) return VK_ERROR_FEATURE_NOT_PRESENT;
    cacheValid_ = cacheable;
    words_.insert(words_.end(), motion.begin(), motion.end());
    return VK_SUCCESS;
}
}  // namespace gpu
