#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <unordered_map>

#include "vulkan/check.h"
#include "vulkan/ray_queries.h"

namespace gpu {
namespace {
constexpr VkBufferUsageFlags addressable = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr VkBufferUsageFlags asStorage =
    addressable | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
constexpr VkBufferUsageFlags asInput =
    addressable | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr VkDeviceSize alignUp(VkDeviceSize n, VkDeviceSize a) {
    return (n + a - 1) & ~(a - 1);
}
constexpr VkDeviceSize mib = 1024 * 1024;

VkResult grow(Resources& r, Buffer& buffer, VkDeviceSize n, VkBufferUsageFlags usage,
              bool host = false) {
    if (n <= buffer.capacity) return VK_SUCCESS;
    Buffer next;
    VK_TRY(host ? r.makeStream(next, n, usage) : r.makeStorage(next, n, usage));
    buffer.swap(next);
    return VK_SUCCESS;
}

VkResult createAcceleration(const RayPipeline& pipe, Acceleration& out,
                            VkAccelerationStructureTypeKHR type,
                            const std::shared_ptr<Buffer>& page, VkDeviceSize offset,
                            VkDeviceSize size) {
    out.storage = page;
    out.bytes   = size;
    out.destroy = pipe.destroy;
    const VkAccelerationStructureCreateInfoKHR info{
        .sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = page->handle,
        .offset = offset,
        .size   = size,
        .type   = type};
    VK_TRY(pipe.create(pipe.device, &info, nullptr, &out.handle));
    const VkAccelerationStructureDeviceAddressInfoKHR address{
        .sType                 = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = out.handle};
    out.address = pipe.address(pipe.device, &address);
    return out.address ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

static_assert(sizeof(assets::Vertex) == 76 && offsetof(assets::Vertex, position) == 0 &&
              offsetof(assets::Vertex, uv) == 24 && offsetof(assets::Vertex, color) == 72);
static_assert(sizeof(VkAccelerationStructureInstanceKHR) == 64);
}  // namespace

Acceleration::~Acceleration() {
    if (handle) destroy(storage->device, handle, nullptr);
}

VkAccelerationStructureBuildGeometryInfoKHR RayFrame::Build::info() const {
    const bool mesh = geometry.geometryType == VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    return {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
            .type  = mesh ? VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR
                          : VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
            .flags = VkBuildAccelerationStructureFlagsKHR(
                mesh && !animated ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR
                                  : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR),
            .mode                     = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
            .dstAccelerationStructure = target ? target->handle : VK_NULL_HANDLE,
            .geometryCount            = 1,
            .pGeometries              = &geometry};
}
void RayFrame::Build::measure(const RayPipeline& pipe) {
    auto build = info();
    VkAccelerationStructureBuildSizesInfoKHR result{
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    pipe.sizes(pipe.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
               &range.primitiveCount, &result);
    scratch = alignUp(result.buildScratchSize, pipe.scratchAlignment);
    size    = result.accelerationStructureSize;
}

VkResult RayFrame::buildBottoms(Resources& r, std::span<const Source> meshes) {
    pending_.clear();
    struct Missing {
        size_t index;
        std::shared_ptr<Acceleration>* cache;
    };
    std::vector<Missing> missing;
    std::vector<std::shared_ptr<Acceleration>> next;
    next.reserve(meshes.size());
    for (const auto& src : meshes) {
        const auto* mesh = src.mesh;
        auto& cache      = *src.cache;
        if (cache && cache->ready) {
            next.push_back(cache);
            continue;
        }
        const auto base         = mesh->page->rayAddress;
        const auto vertices     = src.animated()
                                      ? parameters_.positions + src.vertexBase * sizeof(engine::Vec3)
                                      : base + mesh->range->start;
        Build& b                = pending_.emplace_back();
        b.animated              = src.animated();
        b.geometry.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        b.geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        // Opacity is per placement. The same geometry can carry two different masks.
        b.geometry.geometry.triangles = {
            .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData   = {.deviceAddress = vertices},
            .vertexStride = src.animated() ? sizeof(engine::Vec3) : sizeof(assets::Vertex),
            .maxVertex    = mesh->vertexCount - 1,
            .indexType    = VK_INDEX_TYPE_UINT32,
            .indexData    = {.deviceAddress = base + mesh->indexOffset}};
        b.range.primitiveCount = mesh->count / 3;
        b.measure(pipeline_);
        // Nearby animated mesh sizes often alternate in the same slot. Give
        // them a common 4 KiB size class with at most 12.5% padding. Keep
        // small and immutable meshes at their exact build sizes.
        if (b.animated && b.size >= 32 * 1024) b.size = alignUp(b.size, 4096);
        // Rebuild changed poses into the retired slot's existing allocation.
        if (cache && cache->bytes >= b.size)
            b.target = cache;
        else {
            b.target = std::make_shared<Acceleration>();
            missing.push_back({pending_.size() - 1, src.cache});
        }
        next.push_back(b.target);
    }

    // Pack handles in bounded pages instead of allocating one VkDeviceMemory per mesh.
    for (size_t first = 0; first < missing.size();) {
        size_t end         = first;
        VkDeviceSize bytes = 0;
        while (end < missing.size()) {
            const auto need = alignUp(pending_[missing[end].index].size, 256);
            if (end > first && bytes + need > 32 * mib) break;
            bytes += need;
            ++end;
        }
        auto page = std::make_shared<Buffer>();
        VK_TRY(r.makeStorage(*page, bytes, asStorage));
        VkDeviceSize offset = 0;
        for (size_t j = first; j < end; ++j) {
            const auto& b = pending_[missing[j].index];
            VK_TRY(createAcceleration(pipeline_, *b.target,
                                      VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, page, offset,
                                      b.size));
            offset += alignUp(b.size, 256);
        }
        first = end;
    }
    // A failed acquisition or submission must never publish unbuilt structures.
    // Mesh references keep immutable levels available to the other slot after submit.
    for (const auto& entry : missing)
        *entry.cache = pending_[entry.index].target;
    // Deformation can change bounds without changing a BLAS address.
    if (top_ && (!pending_.empty() || bottoms_ != next)) top_->ready = false;
    bottoms_           = std::move(next);
    stats.meshes       = uint32_t(bottoms_.size());
    stats.built_meshes = uint32_t(pending_.size());
    for (const auto& b : bottoms_)
        stats.bottom_bytes += b->bytes;
    return VK_SUCCESS;
}

VkResult RayFrame::prepareTop(Resources& r,
                              std::vector<VkAccelerationStructureInstanceKHR> instances) {
    const auto bytes = instances.size() * sizeof(VkAccelerationStructureInstanceKHR);
    if (top_ && top_->ready && previous_.size() == instances.size() &&
        (!bytes || std::memcmp(previous_.data(), instances.data(), bytes) == 0)) {
        stats.top_bytes     = top_->bytes;
        stats.scratch_bytes = scratch_.capacity;
        return VK_SUCCESS;
    }
    if (top_) top_->ready = false;
    stats.built_top = true;
    VK_TRY(grow(r, placements,
                std::max<VkDeviceSize>(bytes, sizeof(VkAccelerationStructureInstanceKHR)), asInput,
                true));
    if (bytes) VK_TRY(placements.write(instances.data(), bytes));
    previous_                         = std::move(instances);
    auto& build                       = topBuild_;
    build                             = {};
    build.geometry.sType              = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    build.geometry.geometryType       = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    build.geometry.geometry.instances = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
        .data  = {.deviceAddress = placements.address()}};
    build.range.primitiveCount = stats.instances;
    build.measure(pipeline_);
    if (!top_ || top_->bytes < build.size) {
        auto page = std::make_shared<Buffer>();
        VK_TRY(r.makeStorage(*page, build.size, asStorage));
        auto next = std::make_shared<Acceleration>();
        VK_TRY(createAcceleration(pipeline_, *next, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                                  page, 0, build.size));
        top_        = std::move(next);
        boundBytes_ = 0;
    }
    build.target    = top_;
    stats.top_bytes = top_->bytes;
    // Limit concurrent scratch space. Large individual meshes always get enough.
    VkDeviceSize peak = build.scratch, total = 0;
    for (const auto& b : pending_) {
        total += b.scratch;
        peak = std::max(peak, b.scratch);
    }
    scratchCapacity_ = std::max(peak, std::min(total, 32 * mib));
    const auto align = pipeline_.scratchAlignment;
    VK_TRY(grow(r, scratch_, scratchCapacity_ + align, addressable));
    stats.scratch_bytes = scratch_.capacity;
    return VK_SUCCESS;
}

VkResult RayFrame::prepare(Resources& r, std::span<const engine::Draw> draws,
                           const engine::InstanceScene& population,
                           const engine::ProbeRayRequest& request, const ProbeHistory& history,
                           engine::PointLight primary, const engine::Lighting& lighting) {
    const auto& config = request.settings;
    const auto& grid   = config.grid;
    stats              = {};
    settings_          = config;
    stats.levels       = grid.levels;
    try {
        stats.probes = grid.size();
    } catch (const std::invalid_argument&) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (!std::isfinite(config.max_distance) || config.max_distance <= 0)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (draws.size() > pipeline_.instanceLimit ||
        population.instances.size() > pipeline_.instanceLimit - draws.size())
        return VK_ERROR_FEATURE_NOT_PRESENT;
    stats.instances = uint32_t(draws.size() + population.instances.size());
    static_assert(engine::ProbeRaySettings::rays_per_probe == 64);
    stats.hit_bytes  = VkDeviceSize(stats.probes) * 64 * sizeof(engine::ProbeRayHit);
    stats.readback   = request.readback != nullptr;
    stats.updated    = request.update != nullptr;
    stats.classified = request.update && request.update->classify;
    if (stats.readback || stats.updated)
        stats.direction_bytes = VkDeviceSize(stats.probes) *
                                engine::ProbeRaySettings::rays_per_probe * sizeof(engine::Vec3);
    const auto& basis = engine::ProbeRaySettings::basis();
    static_assert(sizeof(basis) == 64 * 3 * sizeof(float));
    const auto bytes = sizeof(basis) + stats.instances * sizeof(RayObject);
    const VkDeviceSize capacity =
        request.update ? std::max(stats.probes, request.update->reserve_probes) : stats.probes;
    const auto hitCapacity =
        capacity * engine::ProbeRaySettings::rays_per_probe * sizeof(engine::ProbeRayHit);
    if (capacity > UINT32_MAX / sizeof(engine::Probe) || hitCapacity > r.maxStorageBytes ||
        bytes > r.maxStorageBytes)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    parameters_ = {grid.origin,
                   grid.spacing,
                   grid.counts,
                   config.seed,
                   config.pass,
                   config.max_distance,
                   config.mask,
                   uint32_t(stats.direction_bytes != 0),
                   0};

    std::vector<Source> unique;
    std::unordered_map<uint64_t, uint32_t> meshIndex;
    std::unordered_map<VkImageView, uint32_t> imageIndex;
    std::vector<VkDescriptorImageInfo> textures;
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    std::vector<RayObject> table;
    std::vector<HitMaterial> shading;
    if (stats.updated) shading.reserve(stats.instances);
    std::vector<uint32_t> refs;
    instances.reserve(stats.instances);
    table.reserve(stats.instances);
    refs.reserve(stats.instances);
    auto imageSlot = [&](VkImageView view) {
        const auto [it, added] = imageIndex.try_emplace(view, uint32_t(textures.size()));
        if (added) textures.push_back({r.nearest, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        return it->second;
    };
    imageSlot(r.white.view);
    auto place = [&](const engine::Draw& draw, const engine::Mat4& m, engine::ObjectId object,
                     uint32_t pose = UINT32_MAX) -> bool {
        const auto& mesh = r.mesh(draw.mesh);
        const auto& mat  = draw.material;
        if (!mesh.vertexCount || !mesh.count || mesh.count % 3 ||
            mesh.count / 3 > pipeline_.primitiveLimit || !std::isfinite(mat.tiling) || m[3] != 0 ||
            m[7] != 0 || m[11] != 0 || m[15] != 1 || !engine::affine::inverse(m))
            return false;
        const auto key         = (uint64_t(draw.mesh.id) << 32u) | pose;
        const auto [it, added] = meshIndex.try_emplace(key, uint32_t(unique.size()));
        if (added) {
            unique.push_back({&mesh, pose, UINT32_MAX, &mesh.acceleration});
            if (pose != UINT32_MAX) ++stats.posed_meshes;
        }
        refs.push_back(it->second);
        auto& instance = instances.emplace_back();
        // Vulkan wants three rows of four floats. The engine uses column-major Mat4.
        for (size_t row = 0; row < 3; ++row)
            for (size_t col = 0; col < 4; ++col)
                instance.transform.matrix[row][col] = m[4 * col + row];
        instance.instanceCustomIndex = uint32_t(table.size());
        instance.mask                = draw.ray_mask;
        const bool opaque            = mat.alpha.mode == engine::AlphaMode::opaque;
        // Primary rays see every surface. Leave non-casters as candidates
        // so a shadow query can skip them without slowing opaque casters.
        const bool skipShadow = stats.updated && !draw.cast_shadows;
        instance.flags = opaque && !skipShadow ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : 0;
        auto map = [&](uint32_t slot) { return imageSlot(r.materialMap(mat.texture.id, slot)); };
        const auto texture = (stats.updated || !opaque) ? map(0) : 0u;
        uint32_t flags     = uint32_t(mat.alpha.mode) | (mat.vertex_colors ? 4u : 0u) |
                         (uint32_t(draw.ray_mask) << 8u);
        if (stats.updated) {
            auto positive = [](engine::Vec3 c) {
                return c.x >= 0 && c.y >= 0 && c.z >= 0 && std::isfinite(c.x) &&
                       std::isfinite(c.y) && std::isfinite(c.z);
            };
            if (!positive(mat.tint) || !positive(mat.emissive) || mat.emission < 0 ||
                !std::isfinite(mat.emission) || !std::isfinite(mat.metallic) ||
                !std::isfinite(mat.roughness) || !std::isfinite(mat.normal_scale) ||
                (pose != UINT32_MAX && uint64_t(pose) * population.joints >= UINT32_MAX))
                return false;
            flags |= (skipShadow ? 8u : 0u) | (mat.unlit ? 16u : 0u) |
                     (r.normalXY(mat.texture.id) ? 32u : 0u) | (draw.ray_face_normal ? 64u : 0u);
            // The visibility query replaces the baked occlusion map (slot 3).
            shading.push_back({m, mat.tint, mat.emission, mat.emissive, mat.metallic, mat.roughness,
                               mat.normal_scale, map(1), map(2), map(4),
                               pose == UINT32_MAX ? UINT32_MAX : pose * population.joints});
        }
        const auto base = mesh.page->rayAddress;
        auto quantize = [](float v) { return v > 1 ? 4095.f / 4094 : std::round(v * 4094) / 4094; };
        table.push_back({base + mesh.range->start, base + mesh.indexOffset, object.value,
                         mat.material_id.value, texture, flags, mat.tiling,
                         quantize(mat.alpha.factor), quantize(mat.alpha.cutoff), 0});
        return true;
    };
    // Trace the highest-detail source set before camera LOD selection and culling.
    for (const auto& d : draws)
        if (!place(d, d.matrix(), d.object_id)) return VK_ERROR_INITIALIZATION_FAILED;
    for (const auto& a : population.instances) {
        const auto& d = population.models[a.model].near_mesh;
        const auto m  = engine::model_matrix(a.position, {a.scale, a.scale, a.scale}, a.yaw);
        if (!place(d, engine::affine::compose(m, d.matrix()), a.object_id,
                   population.joints ? a.pose : UINT32_MAX))
            return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (textures.size() > pipeline_.textureLimit) return VK_ERROR_FEATURE_NOT_PRESENT;
    VK_TRY(prepareSkin(r, unique, population));
    VK_TRY(buildBottoms(r, unique));
    for (size_t i = 0; i < instances.size(); ++i) {
        instances[i].accelerationStructureReference = bottoms_[refs[i]]->address;
        table[i].vertexBase                         = unique[refs[i]].vertexBase;
    }
    VK_TRY(prepareTop(r, std::move(instances)));
    if (!surfacesValid_ || table != surfaces_) {
        surfacesValid_ = false;
        if (bytes > objects.capacity) boundBytes_ = 0;
        VK_TRY(grow(r, objects, bytes, 0, true));
        void* mapped{};
        VK_TRY(vkMapMemory(r.device, objects.memory, 0, bytes, 0, &mapped));
        std::memcpy(mapped, basis.data(), sizeof(basis));
        if (!table.empty())
            std::memcpy(static_cast<std::byte*>(mapped) + sizeof(basis), table.data(),
                        table.size() * sizeof(RayObject));
        vkUnmapMemory(r.device, objects.memory);
        stats.surface_bytes_written = bytes;
        surfaces_                   = std::move(table);
        surfacesValid_              = true;
    }
    // Keep the original hit ABI. Live updates and captures share an exact direction tail.
    // Keep the direction tail adjacent to active hits. Spare storage must
    // not change the descriptor range, readback layout or dispatch count.
    const auto hitStorage =
        hitCapacity + (stats.direction_bytes ? capacity * engine::ProbeRaySettings::rays_per_probe *
                                                   sizeof(engine::Vec3)
                                             : 0);
    VK_TRY(ProbeScratch::reserve(r, streams_.hits, hitStorage));
    // A different slot may have grown this buffer without changing our range.
    if (hits != streams_.hits) boundBytes_ = 0;
    hits = streams_.hits;
    if (stats.direction_bytes) parameters_.directions = hits->address() + stats.hit_bytes;
    if (stats.readback && readback.capacity < captureBytes()) {
        Buffer next;
        VK_TRY(r.makeReadback(next, captureBytes()));
        readback.swap(next);
    }
    if (!stats.readback) readback.reset();
    VK_TRY(prepareUpdate(r, request, history, std::move(shading)));
    if (stats.updated)
        VK_TRY(detectChanges(r, request, history, primary, lighting, draws, population));
    return bind(textures);
}

void RayFrame::recordBuild(VkCommandBuffer cmd) const {
    const auto base = alignUp(scratch_.address(), pipeline_.scratchAlignment);
    // Each batch uses disjoint storage and scratch ranges. Synchronize before
    // scratch reuse, top-level construction and subsequent ray queries.
    constexpr auto buildStage = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    constexpr auto rw         = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                        VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    const VkMemoryBarrier2 barrier{
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask  = buildStage,
        .srcAccessMask = rw,
        .dstStageMask  = buildStage | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = rw};
    const VkDependencyInfo dependency{.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .memoryBarrierCount = 1,
                                      .pMemoryBarriers    = &barrier};
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> builds;
    std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> ranges;
    size_t first = 0;
    while (first < pending_.size()) {
        VkDeviceSize used = 0;
        builds.clear();
        ranges.clear();
        do {
            const auto& mesh                = pending_[first++];
            auto& build                     = builds.emplace_back(mesh.info());
            build.scratchData.deviceAddress = base + used;
            ranges.push_back(&mesh.range);
            used += mesh.scratch;
        } while (first < pending_.size() && used + pending_[first].scratch <= scratchCapacity_);
        pipeline_.build(cmd, uint32_t(builds.size()), builds.data(), ranges.data());
        vkCmdPipelineBarrier2(cmd, &dependency);
    }
    auto top                      = topBuild_.info();
    top.scratchData.deviceAddress = base;
    const auto* range             = &topBuild_.range;
    pipeline_.build(cmd, 1, &top, &range);
}

void RayFrame::submitted() {
    for (auto& b : pending_)
        b.target->ready = true;
    pending_.clear();
    top_->ready = true;
}
}  // namespace gpu
