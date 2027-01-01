#include "vulkan/geometry.h"

#include <algorithm>
#include <bit>

#include "vulkan/check.h"
#include "vulkan/shader.h"

namespace gpu {
namespace {
enum class Usage { upload, uniform, scratch, indirect, readback };
VkResult reserve(Resources& r, Buffer& b, VkDeviceSize bytes, Usage use) {
    if (b.capacity >= bytes) return VK_SUCCESS;
    if (bytes > r.maxStorageBytes) return VK_ERROR_FEATURE_NOT_PRESENT;
    const auto size = std::min<VkDeviceSize>(std::bit_ceil(bytes), r.maxStorageBytes);
    Buffer next;
    switch (use) {
        case Usage::upload: VK_TRY(r.makeStream(next, size, 0)); break;
        case Usage::uniform:
            VK_TRY(r.makeStream(next, size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT));
            break;
        case Usage::scratch: VK_TRY(r.makeStorage(next, size)); break;
        case Usage::indirect:
            VK_TRY(r.makeStorage(
                next, size,
                VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT));
            break;
        case Usage::readback: VK_TRY(r.makeReadback(next, size)); break;
    }
    b.swap(next);
    return VK_SUCCESS;
}
void dispatch(VkCommandBuffer cmd, VkPipelineLayout layout, VkPipeline pipeline,
              VkDescriptorSet set, MotionWord push, uint32_t groups) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push.data());
    const auto width = std::min(groups, 65535u);
    vkCmdDispatch(cmd, width, (groups + width - 1) / width, 1);
}
}  // namespace

VkResult GeometryPipelines::init(VkDevice device, uint32_t count,
                                 const Instancing::Pipeline& instances) {
    VkDescriptorSetLayoutBinding entries[5]{};
    for (uint32_t i = 0; i < 5; ++i)
        entries[i] = {
            i, i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
            VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    const VkDescriptorSetLayoutCreateInfo info{
        .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = std::size(entries),
        .pBindings    = entries};
    VK_TRY(vkCreateDescriptorSetLayout(device, &info, nullptr, &bindings));
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 28 * count},
                                          {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4 * count}};
    const VkDescriptorPoolCreateInfo poolInfo{
        .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets       = 6 * count,
        .poolSizeCount = std::size(sizes),
        .pPoolSizes    = sizes};
    VK_TRY(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
    for (uint32_t i = 0; i < count; ++i) {
        for (auto& phase : slots[i]) {
            const VkDescriptorSetLayout layouts[] = {bindings, bindings, instances.layout};
            const VkDescriptorSetAllocateInfo alloc{
                .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool     = pool,
                .descriptorSetCount = std::size(layouts),
                .pSetLayouts        = layouts};
            VkDescriptorSet handles[3]{};
            VK_TRY(vkAllocateDescriptorSets(device, &alloc, handles));
            phase = {handles[0], handles[1], handles[2]};
        }
    }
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
    VK_TRY(build("geometry_cull.comp.spv", visibility));
    return build("geometry_pack.comp.spv", compact);
}

void GeometryPipelines::clear(VkDevice device) {
    vkDestroyPipeline(device, visibility, nullptr);
    vkDestroyPipeline(device, compact, nullptr);
    vkDestroyPipelineLayout(device, layout, nullptr);
    vkDestroyDescriptorPool(device, pool, nullptr);
    vkDestroyDescriptorSetLayout(device, bindings, nullptr);
    *this = {};
}

bool GeometryFrame::requested(const engine::Lighting& lighting, std::span<const engine::Draw> draws,
                              const engine::InstanceScene& scene, bool supported) {
    if (draws.empty() && scene.instances.empty()) return false;
    using enum engine::GeometryMode;
    if (lighting.geometry != automatic) return lighting.geometry >= gpu;
    if (!supported) return false;
    if (!scene.instances.empty() && scene.submission != engine::Submission::GpuCull &&
        scene.submission != engine::Submission::GpuOcclusion)
        return false;
    return lighting.local_shadows.filter != engine::LocalShadowFilter::off || draws.size() >= 128 ||
           scene.instances.size() >= 512;
}

void GeometryFrame::reset(bool profile, size_t ordinary, size_t population) {
    enabled = occlusion = actors = skinned = false;
    measured                               = profile;
    snapshot                               = {};
    stats_                                 = {};
    stats_.ordinary                        = uint32_t(ordinary);
    stats_.instances                       = uint32_t(population);
    pending_.clear();
}

VkResult GeometryFrame::prepare(Resources& r, const GeometryPipelines& compute,
                                const Pipelines& graphics, uint32_t slot,
                                const Instancing& instances, const engine::InstanceScene& scene,
                                std::span<const engine::Draw> draws,
                                const engine::Lighting& lighting, const engine::Camera& camera,
                                float aspect, VkExtent2D size, const TemporalUniforms& temporal,
                                std::span<const MotionWord> motion, const ClusterFrame& clusters,
                                const DepthHistory& previous, const LocalShadows& local) {
    if (!compute.layout) return VK_ERROR_FEATURE_NOT_PRESENT;
    enabled            = true;
    pipelines_         = &compute;
    sets_              = &compute.slots[slot];
    joints_            = scene.joints;
    actors             = !scene.instances.empty();
    skinned            = actors && joints_;
    reuseDepth_        = clusters.reuseDepth;
    prepass_           = reuseDepth_ || clusters.hasPyramid();
    const bool predict = lighting.geometry == engine::GeometryMode::predict;
    occlusion =
        clusters.hasPyramid() && (predict || lighting.geometry == engine::GeometryMode::hiz);

    Params view{};
    view.eye        = camera.position;
    view.clip       = temporal.projection(camera, aspect);
    view.planes     = temporal.visibility(camera, aspect, !motion.empty()).planes;
    sunCount_       = lighting.shadow_passes();
    localCount_     = local.count();
    view.offsets[3] = localCount_;
    for (uint32_t i = 0; i < localCount_; ++i) {
        view.local[i]   = local.face(i);
        faceIndices_[i] = local.index(i);
    }
    for (uint32_t i = 0; i < lighting.shadow_passes(); ++i)
        view.tiles[i] = ShadowTile(lighting, camera, i,
                                   lighting.shadow_passes() > 1 ? shadowSize / 2 : shadowSize)
                            .parameters();
    if (occlusion && predict) {
        if (previous.buffer && previous.submission && previous.size.width == size.width &&
            previous.size.height == size.height && previous.effect == lighting.effect) {
            snapshot              = previous;
            view.previous         = previous.projection;
            stats_.previous_depth = previous.submission;
        } else {
            snapshot.buffer = std::make_shared<Buffer>();
            VK_TRY(r.makeStorage(*snapshot.buffer, clusters.pyramidBytes(),
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT));
        }
        snapshot.size       = size;
        snapshot.projection = view.clip;
        snapshot.effect     = lighting.effect;
    }
    view.dims = {size.width, size.height, uint32_t(usesHistory()),
                 uint32_t(lighting.cull_shadow_casters)};
    VK_TRY(r.texturePages(textures_));
    VK_TRY(build(r, graphics, scene, draws, lighting, camera, view, motion));

    const auto bytes = VkDeviceSize(words_.size()) * sizeof(Word);
    VK_TRY(reserve(r, table, bytes, Usage::upload));
    VK_TRY(reserve(r, params, sizeof(view), Usage::uniform));
    VK_TRY(table.write(words_.data(), bytes));
    VK_TRY(params.write(&view, sizeof(view)));
    stats_.buffer_bytes = table.size + params.size;
    if (actors) stats_.buffer_bytes += instances.actors().size;
    if (skinned) stats_.buffer_bytes += instances.palette().size;
    for (uint32_t i = 0; i <= (occlusion ? 1u : 0u); ++i) {
        auto& phase   = i ? late : early;
        phase.reverse = !motion.empty() && !reuseDepth_ && (i || !occlusion);
        const auto selected =
            selectionCount(rows_, stats_.instances, i ? 0 : sunCount_ + localCount_);
        VK_TRY(reserve(r, phase.visibility, 4ull * (rows_ + stats_.instances), Usage::scratch));
        VK_TRY(reserve(r, phase.selected, 8ull * selected, Usage::scratch));
        VK_TRY(reserve(r, phase.args,
                       phase.bytes() + (phase.reverse ? sizeof(VkDrawIndexedIndirectCommand) *
                                                            VkDeviceSize(late.commands)
                                                      : 0),
                       Usage::indirect));
        stats_.buffer_bytes += phase.visibility.size + phase.selected.size + phase.args.size;
        bind(r, instances, clusters, i != 0);
    }
    if (measured) {
        VK_TRY(
            reserve(r, readback, early.bytes() + (occlusion ? late.bytes() : 0), Usage::readback));
        stats_.buffer_bytes += readback.size;
    }
    return VK_SUCCESS;
}

void GeometryFrame::bind(const Resources& r, const Instancing& instances,
                         const ClusterFrame& clusters, bool second) {
    const auto& phase = second ? late : early;
    const auto& sets  = (*sets_)[second];
    VkWriteDescriptorSet writes[13]{};
    VkDescriptorBufferInfo buffers[13]{};
    uint32_t count = 0;
    auto set = [&](VkDescriptorSet dst, uint32_t index, const Buffer& b, bool uniform = false) {
        buffers[count] = {b.handle, 0, b.capacity};
        writes[count]  = {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                          .dstSet          = dst,
                          .dstBinding      = index,
                          .descriptorCount = 1,
                          .descriptorType  = uniform ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                     : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                          .pBufferInfo     = &buffers[count]};
        ++count;
    };
    set(sets.cull, 0, table);
    set(sets.cull, 1, instances.actors());
    set(sets.cull, 2, phase.visibility);
    set(sets.cull, 3, second ? clusters.hierarchy : usesHistory() ? *snapshot.buffer : table);
    set(sets.cull, 4, params, true);
    set(sets.pack, 0, table);
    set(sets.pack, 1, phase.visibility);
    set(sets.pack, 2, phase.selected);
    set(sets.pack, 3, phase.args);
    set(sets.graphics, 0, instances.actors());
    set(sets.graphics, 1, phase.selected);
    set(sets.graphics, 2, instances.palette());
    set(sets.graphics, 5, table);
    vkUpdateDescriptorSets(r.device, count, writes, 0, nullptr);
}

void GeometryFrame::cull(VkCommandBuffer cmd, bool second) const {
    dispatch(cmd, pipelines_->layout, pipelines_->visibility, (*sets_)[second].cull,
             {uint32_t(second), 0, 0, 0}, (rows_ + stats_.instances + 127) / 128);
}
void GeometryFrame::pack(VkCommandBuffer cmd, bool second) const {
    const auto& phase = second ? late : early;
    dispatch(cmd, pipelines_->layout, pipelines_->compact, (*sets_)[second].pack,
             {taskBase_, phase.tasks, phase.commands, phase.reverse ? late.tasks : 0u},
             phase.tasks);
}

void GeometryFrame::save(VkCommandBuffer cmd, const ClusterFrame& clusters) const {
    const VkBufferCopy copy{0, 0, clusters.pyramidBytes()};
    vkCmdCopyBuffer(cmd, clusters.hierarchy.handle, snapshot.buffer->handle, 1, &copy);
}

void GeometryFrame::release() {
    cacheValid_ = false;
    textures_.clear();
    snapshot = {};
    table.reset();
    params.reset();
    // A completed profile can still be pending collection across a scene boundary.
    for (auto* phase : {&early, &late}) {
        phase->visibility.reset();
        phase->selected.reset();
        phase->args.reset();
    }
}
}  // namespace gpu
