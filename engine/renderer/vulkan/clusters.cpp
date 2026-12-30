#include "vulkan/clusters.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "vulkan/check.h"
#include "vulkan/shader.h"

namespace gpu {
namespace {
constexpr uint32_t slices = 24, tileSize = 32, maxGroups = 32;
constexpr uint32_t divide(uint32_t n, uint32_t d) {
    return (n - 1) / d + 1;
}
struct Pair {
    float a[4], b[4];
};
static_assert(sizeof(Pair) == 32);

VkResult reserve(Resources& r, Buffer& buffer, VkDeviceSize bytes, bool readback = false) {
    if (bytes <= buffer.capacity) return VK_SUCCESS;
    if (bytes > r.maxStorageBytes) return VK_ERROR_FEATURE_NOT_PRESENT;
    Buffer next;
    if (readback) {
        VK_TRY(r.makeReadback(next, bytes));
    } else {
        VK_TRY(r.makeStorage(next, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT));
    }
    buffer.swap(next);
    return VK_SUCCESS;
}
}  // namespace

VkResult ClusterPipelines::init(VkDevice device, uint32_t slots) {
    constexpr VkDescriptorSetLayoutBinding entries[] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    const VkDescriptorSetLayoutCreateInfo info{
        .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = std::size(entries),
        .pBindings    = entries};
    VK_TRY(vkCreateDescriptorSetLayout(device, &info, nullptr, &bindings));
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, slots},
                                          {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, slots},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * slots}};
    const VkDescriptorPoolCreateInfo poolInfo{
        .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets       = slots,
        .poolSizeCount = std::size(sizes),
        .pPoolSizes    = sizes};
    VK_TRY(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool     = pool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &bindings};
    for (uint32_t i = 0; i < slots; ++i)
        VK_TRY(vkAllocateDescriptorSets(device, &alloc, &sets[i]));
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 * sizeof(uint32_t)};
    const VkPipelineLayoutCreateInfo spec{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .setLayoutCount         = 1,
                                          .pSetLayouts            = &bindings,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges    = &range};
    VK_TRY(vkCreatePipelineLayout(device, &spec, nullptr, &layout));
    auto build = [&](const char* name, VkPipeline& handle) -> VkResult {
        Shader shader{device};
        VK_TRY(shader.load(name));
        const VkComputePipelineCreateInfo pipeline{
            .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage  = {.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                       .stage  = VK_SHADER_STAGE_COMPUTE_BIT,
                       .module = shader.module,
                       .pName  = "main"},
            .layout = layout};
        return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &handle);
    };
    VK_TRY(build("pyramid.comp.spv", reduce));
    return build("clusters.comp.spv", assign);
}

void ClusterPipelines::clear(VkDevice device) {
    vkDestroyPipeline(device, reduce, nullptr);
    vkDestroyPipeline(device, assign, nullptr);
    vkDestroyPipelineLayout(device, layout, nullptr);
    vkDestroyDescriptorPool(device, pool, nullptr);
    vkDestroyDescriptorSetLayout(device, bindings, nullptr);
    *this = {};
}

VkResult ClusterFrame::upload(Resources& r, const engine::Lighting& lighting) {
    const auto n = lighting.points.size() + lighting.spots.size();
    if (n > r.maxLights) return VK_ERROR_FEATURE_NOT_PRESENT;
    if (!n) return VK_SUCCESS;
    const auto bytes = VkDeviceSize(n) * 2 * sizeof(Pair);
    if (bytes > lights.capacity) {
        Buffer next;
        VK_TRY(
            r.makeStream(next, std::min<VkDeviceSize>(std::bit_ceil(bytes), r.maxStorageBytes), 0));
        lights.swap(next);
    }
    void* mapped = nullptr;
    VK_TRY(vkMapMemory(r.device, lights.memory, 0, bytes, 0, &mapped));
    auto* records = static_cast<Pair*>(mapped);
    size_t i      = 0;
    auto pack     = [&](const auto& light) {
        const auto p = light.position, c = light.intensity;
        records[i] = {{p.x, p.y, p.z, light.range},
                      {c.x, c.y, c.z, std::bit_cast<float>(light.light_id.value)}};
        if (light.range == 0) ++stats_.unbounded;
    };
    for (const auto& light : lighting.points) {
        pack(light);
        records[n + i] = {{0, 0, 0, -1}, {0, light.radius * light.radius, 0, 0}};
        ++i;
    }
    for (const auto& light : lighting.spots) {
        pack(light);
        const auto d =
            light.direction * (1.f / std::sqrt(engine::dot(light.direction, light.direction)));
        const float co = std::max(0.f, std::cos(light.outer_angle));
        // The minimum sphere contains the cone apex for narrow beams.
        // For wider beams its equator coincides with the outer rim.
        const bool narrow  = co * co >= .5f;
        const float offset = narrow ? light.range * (.5f / co) : light.range * co;
        const float radius = narrow ? offset : light.range * std::sin(light.outer_angle);
        records[n + i]     = {
            {d.x, d.y, d.z, co},
            {std::cos(light.inner_angle), light.radius * light.radius, offset, radius}};
        ++i;
    }
    vkUnmapMemory(r.device, lights.memory);
    stats_.light_bytes = lights.size;
    return VK_SUCCESS;
}

VkResult ClusterFrame::prepare(Resources& r, VkExtent2D size, const engine::Camera& camera,
                               const engine::Lighting& lighting, bool standardCoverage,
                               bool profile, bool needDepth) {
    pyramidBytes_ = 0;
    uniforms      = {};
    stats_        = {};
    levels_.clear();
    measured = reuseDepth = false;
    VK_TRY(upload(r, lighting));
    stats_.lights = uint32_t(lighting.points.size() + lighting.spots.size());
    using enum engine::LightMode;
    if (lighting.light_mode == single_pass) return VK_SUCCESS;
    // Temporal AA can produce depth alongside velocity for standard coverage,
    // including frames which do not need any local light assignment.
    const bool small = lighting.light_mode == automatic && stats_.lights - stats_.unbounded < 32;
    const bool assignLights = !small && lighting.light_mode != all;
    const bool partial      = needDepth && lighting.geometry == engine::GeometryMode::predict;
    reuseDepth              = standardCoverage && !partial &&
                 (needDepth || !small || (lighting.antialiasing && lighting.temporal_aa));
    if (!assignLights && !needDepth) return VK_SUCCESS;

    // Increase tile size at very high resolutions to bound memory per slot.
    uint32_t tile       = tileSize;
    const auto limit    = std::min(r.maxStorageBytes, 64u << 20);
    const auto required = [&] {
        return uint64_t(divide(size.width, tile)) * divide(size.height, tile) * slices *
               (1 + 2 * maxGroups) * 4;
    };
    while (required() > limit)
        tile *= 2;
    uint32_t w = size.width, h = size.height, src = UINT32_MAX, offset = 0, tileOffset = 0;
    for (uint32_t side = 2;; side *= 2) {
        levels_.push_back({w, h, src, offset});
        w = divide(w, 2);
        h = divide(h, 2);
        if (side <= tile) tileOffset = offset;
        src = offset;
        // Extremely large targets can exceed the device storage range. Keep
        // the same surface output by selecting the complete list in that case.
        if (uint64_t(offset) + uint64_t(w) * h > r.maxStorageBytes / 4) return VK_SUCCESS;
        offset += w * h;
        if (w == 1 && h == 1) break;
    }
    pyramidBytes_ = VkDeviceSize(offset) * sizeof(float);
    VK_TRY(reserve(r, hierarchy, pyramidBytes_));
    if (!assignLights) return VK_SUCCESS;
    stats_.tiles_x = divide(size.width, tile);
    stats_.tiles_y = divide(size.height, tile);
    stats_.slices  = slices;
    // Each group addresses 32 adjacent indices. Keep capacity stable across
    // ordinary light-count changes and cap the worst case at 64 words per cell.
    stats_.group_capacity = std::min(maxGroups, std::bit_ceil((stats_.lights + 31u) / 32u));
    const auto countBytes = VkDeviceSize(cellCount()) * sizeof(uint32_t);
    VK_TRY(reserve(r, lists, countBytes * (2 * stats_.group_capacity + 1)));
    measured = profile;
    if (measured) VK_TRY(reserve(r, counts, countBytes, true));
    stats_.pyramid_bytes  = hierarchy.size;
    stats_.list_bytes     = lists.size;
    stats_.readback_bytes = measured ? counts.size : 0;
    const auto nearLog    = std::log2(camera.nearest);
    uniforms              = {{stats_.tiles_x, stats_.tiles_y, slices, tile},
                             {stats_.group_capacity, tileOffset, size.width, size.height},
                             {camera.nearest, camera.farthest, nearLog,
                              std::max((std::log2(camera.farthest) - nearLog) / slices, 1.e-7f)}};
    return VK_SUCCESS;
}

void ClusterFrame::bind(const Resources& r, const FrameResources& frame,
                        const ClusterPipelines& pipelines, uint32_t slot) {
    // Statically used bindings need valid storage even when a shader branch
    // skips the read. The camera buffer is also storage-capable for empty lists.
    const auto& table                      = stats_.lights ? lights : frame.camera;
    const auto& indices                    = active() ? lists : frame.camera;
    const VkDescriptorBufferInfo buffers[] = {{table.handle, 0, table.capacity},
                                              {indices.handle, 0, indices.capacity},
                                              {frame.camera.handle, 0, frame.camera.capacity},
                                              {hierarchy.handle, 0, hierarchy.capacity}};
    VkWriteDescriptorSet writes[7]{};
    uint32_t count = 0;
    auto buffer    = [&](VkDescriptorSet set, uint32_t binding, uint32_t index) {
        writes[count++] = {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                              .dstSet          = set,
                              .dstBinding      = binding,
                              .descriptorCount = 1,
                              .descriptorType  = binding == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                              : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                              .pBufferInfo     = &buffers[index]};
    };
    buffer(frame.frameSet, 7, 0);
    buffer(frame.frameSet, 8, 1);
    VkDescriptorImageInfo depth{};
    if (hasPyramid()) {
        computeSet_ = pipelines.sets[slot];
        buffer(computeSet_, 0, 2);
        buffer(computeSet_, 7, 0);
        buffer(computeSet_, 8, 1);
        buffer(computeSet_, 9, 3);
        depth           = {r.nearest, frame.targets.prepass->view,
                           VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        writes[count++] = {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                           .dstSet          = computeSet_,
                           .dstBinding      = 4,
                           .descriptorCount = 1,
                           .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                           .pImageInfo      = &depth};
    }
    vkUpdateDescriptorSets(r.device, count, writes, 0, nullptr);
}

void ClusterFrame::reduce(VkCommandBuffer cmd, const ClusterPipelines& pipelines) const {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines.layout, 0, 1,
                            &computeSet_, 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines.reduce);
    const VkMemoryBarrier2 mip{.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                               .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                               .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                               .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT};
    const VkDependencyInfo ready{.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                 .memoryBarrierCount = 1,
                                 .pMemoryBarriers    = &mip};
    for (const auto& level : levels_) {
        if (level.source != UINT32_MAX) vkCmdPipelineBarrier2(cmd, &ready);
        vkCmdPushConstants(cmd, pipelines.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(level),
                           &level);
        vkCmdDispatch(cmd, divide(level.width, 16), divide(level.height, 16), 1);
    }
}
void ClusterFrame::assign(VkCommandBuffer cmd, const ClusterPipelines& pipelines) const {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines.layout, 0, 1,
                            &computeSet_, 0, nullptr);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines.assign);
    vkCmdDispatch(cmd, stats_.tiles_x, stats_.tiles_y, 1);
}
void ClusterFrame::readCounts(VkCommandBuffer cmd) const {
    const VkBufferCopy region{0, 0, VkDeviceSize(cellCount()) * sizeof(uint32_t)};
    vkCmdCopyBuffer(cmd, lists.handle, counts.handle, 1, &region);
}
VkResult ClusterFrame::collect(VkDevice device, engine::profile::Frame& result) const {
    if (!measured) return VK_SUCCESS;
    void* data = nullptr;
    VK_TRY(vkMapMemory(device, counts.memory, 0, VK_WHOLE_SIZE, 0, &data));
    auto& stats        = result.previous_clusters.emplace(stats_);
    const auto* values = static_cast<const uint32_t*>(data);
    for (uint32_t i = 0; i < cellCount(); ++i) {
        if (values[i] == UINT32_MAX) continue;
        const auto n = values[i] & 0x7fffffffu;
        ++stats.active;
        stats.occupied += n > 0;
        stats.maximum = std::max(stats.maximum, n);
        stats.references += n;
        stats.overflow += values[i] >> 31;
    }
    vkUnmapMemory(device, counts.memory);
    return VK_SUCCESS;
}
void ClusterFrame::release() {
    lights.reset();
    hierarchy.reset();
    lists.reset();
    // A delayed profile result can still refer to the completed count copy.
}

}  // namespace gpu
