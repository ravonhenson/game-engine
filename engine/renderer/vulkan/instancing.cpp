#include "vulkan/instancing.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include "vulkan/check.h"
#include "vulkan/shader.h"

namespace gpu {
VkResult Instancing::reserve(Resources& r, Slot slot, size_t bytes) {
    if (capacity_[slot] >= bytes) return VK_SUCCESS;
    // Preserve the bound descriptor if growing its replacement fails.
    Buffer next;
    const auto size          = std::bit_ceil(bytes);
    VkBufferUsageFlags usage = slot == arguments ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0;
    if (slot == poses && r.rayQueries) usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VK_TRY(r.makeStream(next, size, usage));
    auto& b = buffers_[slot];
    b.swap(next);
    capacity_[slot] = size;
    const VkDescriptorBufferInfo info{b.handle, 0, size};
    const VkWriteDescriptorSet write{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .dstSet          = set,
                                     .dstBinding      = uint32_t(slot),
                                     .descriptorCount = 1,
                                     .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                     .pBufferInfo     = &info};
    vkUpdateDescriptorSets(r.device, 1, &write, 0, nullptr);
    return VK_SUCCESS;
}

VkResult Instancing::Pipeline::init(VkDevice device) {
    Shader shader{device};
    VK_TRY(shader.load("cull.comp.spv"));
    VkDescriptorSetLayoutBinding bindings[slots]{};
    for (unsigned i = 0; i < slots; ++i) {
        VkShaderStageFlags stages = 0;
        if (i != poses && i != identities) stages |= VK_SHADER_STAGE_COMPUTE_BIT;
        if (i <= poses || i == identities) stages |= VK_SHADER_STAGE_VERTEX_BIT;
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr};
    }
    const VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = slots,
        .pBindings    = bindings};
    VK_TRY(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout));
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(View)};
    const VkPipelineLayoutCreateInfo spec{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .setLayoutCount         = 1,
                                          .pSetLayouts            = &layout,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges    = &range};
    VK_TRY(vkCreatePipelineLayout(device, &spec, nullptr, &computeLayout));
    const VkComputePipelineCreateInfo pipeline{
        .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage  = {.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage  = VK_SHADER_STAGE_COMPUTE_BIT,
                   .module = shader.module,
                   .pName  = "main"},
        .layout = computeLayout};
    return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &handle);
}

void Instancing::Pipeline::clear(VkDevice device) {
    vkDestroyPipeline(device, handle, nullptr);
    vkDestroyPipelineLayout(device, computeLayout, nullptr);
    vkDestroyDescriptorSetLayout(device, layout, nullptr);
}

VkResult Instancing::init(Resources& r, const Pipeline& pipeline) {
    pipeline_ = &pipeline;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * slots};
    const VkDescriptorPoolCreateInfo pool{.sType   = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                          .maxSets = 2,
                                          .poolSizeCount = 1,
                                          .pPoolSizes    = &size};
    VK_TRY(vkCreateDescriptorPool(r.device, &pool, nullptr, &pool_));
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool     = pool_,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &pipeline.layout};
    VK_TRY(vkAllocateDescriptorSets(r.device, &alloc, &set));
    VK_TRY(vkAllocateDescriptorSets(r.device, &alloc, &motionSet));
    // Ordinary single-object draws share the vertex shaders and require valid descriptors.
    for (unsigned i = 0; i < slots; ++i)
        VK_TRY(reserve(r, Slot(i), 64));
    return VK_SUCCESS;
}
// Reuse the identity binding for motion. The two layouts are identical,
// including the four-storage-buffer vertex-stage limit on smaller GPUs.
VkResult Instancing::prepareMotion(Resources& r, std::span<const MotionWord> words) {
    if (words.size_bytes() > r.maxStorageBytes) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (words.size_bytes() > motion.capacity) {
        Buffer next;
        const auto size = std::min<size_t>(std::bit_ceil(words.size_bytes()), r.maxStorageBytes);
        VK_TRY(r.makeStream(next, size, 0));
        motion.swap(next);
    }
    VkDescriptorBufferInfo info[4]{};
    VkWriteDescriptorSet writes[4]{};
    uint32_t i = 0;
    for (auto slot : {population, indices, poses, identities}) {
        const auto& b = slot == identities ? motion : buffers_[slot];
        info[i]       = {b.handle, 0, b.capacity};
        writes[i]     = {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                         .dstSet          = motionSet,
                         .dstBinding      = uint32_t(slot),
                         .descriptorCount = 1,
                         .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                         .pBufferInfo     = &info[i]};
        ++i;
    }
    vkUpdateDescriptorSets(r.device, i, writes, 0, nullptr);
    stats_.buffer_bytes += motion.size;
    return motion.write(words.data(), words.size_bytes());
}

void Instancing::clear(VkDevice device) {
    motion.reset();
    vkDestroyDescriptorPool(device, pool_, nullptr);
    for (auto& buffer : buffers_)
        buffer.reset();
}

VkResult Instancing::collect(VkDevice device, engine::profile::Frame& frame) {
    if (!stats_.supplied) return VK_SUCCESS;
    if (compute_) {
        void* mapped{};
        VK_TRY(vkMapMemory(device, buffers_[arguments].memory, 0, VK_WHOLE_SIZE, 0, &mapped));
        std::memcpy(commands_.data(), mapped, modelCount_ * 2 * sizeof(Command));
        vkUnmapMemory(device, buffers_[arguments].memory);
    }
    for (uint32_t i = 0; i < modelCount_ * 2; ++i) {
        stats_.visible += commands_[i].args.instanceCount;
        if (i % 2 == 0) stats_.detailed += commands_[i].args.instanceCount;
    }
    frame.previous_instances = stats_;
    stats_                   = {};
    return VK_SUCCESS;
}

// Both submission paths share the same source population and pose upload.
VkResult Instancing::prepareActors(Resources& r, const engine::InstanceScene& scene) {
    modelCount_ = 0;
    stats_      = {};
    compute_    = false;
    if (scene.instances.empty()) return VK_SUCCESS;
    VK_TRY(reserve(r, population, scene.instances.size_bytes()));
    VK_TRY(buffers_[population].write(scene.instances.data(), scene.instances.size_bytes()));
    if (!std::ranges::equal(palette_, scene.poses)) {
        palette_.clear();
        if (!scene.poses.empty()) {
            VK_TRY(reserve(r, poses, scene.poses.size_bytes()));
            VK_TRY(buffers_[poses].write(scene.poses.data(), scene.poses.size_bytes()));
            palette_.assign(scene.poses.begin(), scene.poses.end());
        }
    }
    return VK_SUCCESS;
}
VkResult Instancing::prepare(Resources& r, const engine::InstanceScene& scene,
                             const engine::Camera& camera, const engine::Frustum& frustum,
                             uint32_t shadowPasses, bool reference) {
    using engine::Submission;
    VK_TRY(prepareActors(r, scene));
    const auto n = static_cast<uint32_t>(scene.instances.size());
    modelCount_  = n ? static_cast<uint32_t>(scene.models.size()) : 0;
    stats_       = {};
    compute_     = false;
    if (!n) return VK_SUCCESS;
    models_.assign(scene.models.begin(), scene.models.end());
    joints_              = scene.joints;
    individual_          = scene.submission == Submission::Individual;
    const bool occlusion = scene.submission == Submission::GpuOcclusion;
    compute_             = !reference && (occlusion || scene.submission == Submission::GpuCull);
    indirect_            = compute_ || scene.submission == Submission::Indirect;
    const auto walls     = occlusion ? uint32_t(scene.occluders.size()) : 0u;
    view_                = View{frustum, camera.position, 0, n, modelCount_, walls, 0};
    counts_.assign(modelCount_, 0);
    for (const auto& inst : scene.instances)
        ++counts_[inst.model];

    // Each model gets one range per LOD and a separate unculled shadow range.
    // Even if every instance chooses the same LOD, the storage is bounded by 3N.
    commands_.assign(3 * modelCount_, {});
    ids_.resize(3 * n);
    bounds_.clear();
    uint32_t base = 0;
    for (uint32_t i = 0; i < modelCount_; ++i) {
        const auto& model   = models_[i];
        const auto distance = model.lod_distance;
        bounds_.push_back({model.center_y, model.radius, distance * distance, 0});
        for (unsigned lod = 0; lod < 2; ++lod) {
            auto& command = commands_[i * 2 + lod];
            command.base  = base + lod * n;
            command.args.indexCount =
                r.mesh(lod ? model.far_mesh.mesh : model.near_mesh.mesh).count;
        }
        commands_[2 * modelCount_ + i].base = base + 2 * n;
        base += counts_[i];
    }
    for (uint32_t i = 0; i < walls; ++i) {
        const auto& w = scene.occluders[i];
        bounds_.push_back({w.min_x, w.min_y, w.max_x, w.max_y});
        bounds_.push_back({w.z, 0, 0, 0});
    }
    for (uint32_t i = 0; i < n; ++i) {
        const auto& inst = scene.instances[i];
        if (shadowPasses) {
            auto& cmd                                 = commands_[2 * modelCount_ + inst.model];
            ids_[cmd.base + cmd.args.instanceCount++] = i;
        }
        if (compute_) continue;
        const auto& spec  = bounds_[inst.model];
        const auto center = inst.position + engine::Vec3{0, spec[0] * inst.scale, 0};
        if (!reference && !view_->frustum.intersects(center, spec[1] * inst.scale)) continue;
        const auto delta = center + camera.position * -1.f;
        auto& cmd        = commands_[2 * inst.model + (dot(delta, delta) >= spec[2])];
        ids_[cmd.base + cmd.args.instanceCount++] = i;
    }

    auto upload = [&](Slot slot, auto data) -> VkResult {
        if (data.empty()) return VK_SUCCESS;
        VK_TRY(reserve(r, slot, data.size_bytes()));
        return buffers_[slot].write(data.data(), data.size_bytes());
    };
    VK_TRY(reserve(r, indices, ids_.size() * sizeof(uint32_t)));
    if (!compute_ || shadowPasses) VK_TRY(upload(indices, std::span(ids_)));
    if (indirect_) VK_TRY(upload(arguments, std::span(commands_).first(2 * modelCount_)));
    if (compute_) VK_TRY(upload(bounds, std::span(bounds_)));
    // A single pair per model and LOD, independent of the visible instance order.
    // Update the per-slot table only when the model bindings change.
    bool changed = modelIds_.size() != 2 * modelCount_;
    modelIds_.resize(2 * modelCount_);
    for (uint32_t i = 0; i < modelIds_.size(); ++i) {
        const auto& model = models_[i / 2];
        const auto& item  = i % 2 ? model.far_mesh : model.near_mesh;
        const std::array pair{item.mesh.geometry_id.value, item.material.material_id.value};
        changed |= modelIds_[i] != pair;
        modelIds_[i] = pair;
    }
    if (changed) {
        const auto result = upload(identities, std::span(modelIds_));
        if (result != VK_SUCCESS) {
            modelIds_.clear();
            return result;
        }
    }
    stats_.supplied = n;
    for (auto& b : buffers_)
        stats_.buffer_bytes += b.size;
    return VK_SUCCESS;
}

void Instancing::dispatch(VkCommandBuffer cmd) const {
    if (!compute_) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_->handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_->computeLayout, 0, 1,
                            &set, 0, nullptr);
    vkCmdPushConstants(cmd, pipeline_->computeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(View),
                       &*view_);
    vkCmdDispatch(cmd, (view_->count + 63) / 64, 1, 1);
}
}  // namespace gpu
