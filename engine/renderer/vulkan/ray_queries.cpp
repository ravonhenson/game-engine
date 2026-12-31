#include "vulkan/ray_queries.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>

#include "vulkan/check.h"
#include "vulkan/shader.h"

namespace gpu {
namespace {
template <class T>
bool loadFunction(VkDevice device, T& fn, const char* name) {
    fn = reinterpret_cast<T>(vkGetDeviceProcAddr(device, name));
    return fn != nullptr;
}
}  // namespace

RayPipeline::~RayPipeline() {
    if (blend) vkDestroyPipeline(device, blend, nullptr);
    if (light) vkDestroyPipeline(device, light, nullptr);
    if (place) vkDestroyPipeline(device, place, nullptr);
    if (skin) vkDestroyPipeline(device, skin, nullptr);
    if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
    if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
    if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
}
VkResult RayPipeline::init(VkDevice logical, VkPhysicalDevice physical,
                           VkDescriptorSetLayout frame) {
    device = logical;
    if (!loadFunction(device, create, "vkCreateAccelerationStructureKHR") ||
        !loadFunction(device, destroy, "vkDestroyAccelerationStructureKHR") ||
        !loadFunction(device, sizes, "vkGetAccelerationStructureBuildSizesKHR") ||
        !loadFunction(device, address, "vkGetAccelerationStructureDeviceAddressKHR") ||
        !loadFunction(device, build, "vkCmdBuildAccelerationStructuresKHR"))
        return VK_ERROR_EXTENSION_NOT_PRESENT;

    VkPhysicalDeviceAccelerationStructurePropertiesKHR acceleration{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 properties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                           .pNext = &acceleration};
    vkGetPhysicalDeviceProperties2(physical, &properties);
    const auto& limits = properties.properties.limits;
    scratchAlignment   = acceleration.minAccelerationStructureScratchOffsetAlignment;
    instanceLimit      = uint32_t(std::min<uint64_t>(0x1000000, acceleration.maxInstanceCount));
    primitiveLimit     = uint32_t(std::min<uint64_t>(UINT32_MAX, acceleration.maxPrimitiveCount));
    // Frame set 1 has eleven sampled images. Compute uses just the sky,
    // the camera/light uniforms and the local light table from that set.
    const auto allImages =
        std::min(limits.maxDescriptorSetSamplers, limits.maxDescriptorSetSampledImages);
    const auto computeImages =
        std::min(limits.maxPerStageDescriptorSamplers, limits.maxPerStageDescriptorSampledImages);
    if (allImages <= 11 || computeImages <= 1 || limits.maxPerStageResources <= 6)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    textureLimit =
        std::min({4096u, allImages - 11, computeImages - 1, limits.maxPerStageResources - 6});
    if (!scratchAlignment || !textureLimit || !instanceLimit || !primitiveLimit ||
        !acceleration.maxPerStageDescriptorAccelerationStructures ||
        !acceleration.maxDescriptorSetAccelerationStructures)
        return VK_ERROR_FEATURE_NOT_PRESENT;

    constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
    const VkDescriptorSetLayoutBinding bindings[]{
        {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, compute, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute, nullptr},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, textureLimit, compute, nullptr}};
    const VkDescriptorBindingFlags flags[]{0, 0, 0,
                                           VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT};
    const VkDescriptorSetLayoutBindingFlagsCreateInfo detail{
        .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount  = uint32_t(std::size(flags)),
        .pBindingFlags = flags};
    const VkDescriptorSetLayoutCreateInfo descriptors{
        .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext        = &detail,
        .bindingCount = uint32_t(std::size(bindings)),
        .pBindings    = bindings};
    VkDescriptorSetVariableDescriptorCountLayoutSupport variable{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_LAYOUT_SUPPORT};
    VkDescriptorSetLayoutSupport support{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT,
                                         .pNext = &variable};
    vkGetDescriptorSetLayoutSupport(device, &descriptors, &support);
    if (!support.supported || !variable.maxVariableDescriptorCount)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    textureLimit = std::min(textureLimit, variable.maxVariableDescriptorCount);
    VK_TRY(vkCreateDescriptorSetLayout(device, &descriptors, nullptr, &setLayout));
    const VkDescriptorSetLayout sets[]{setLayout, frame};
    const VkPushConstantRange push{compute, 0, 128};
    const VkPipelineLayoutCreateInfo spec{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .setLayoutCount         = uint32_t(std::size(sets)),
                                          .pSetLayouts            = sets,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges    = &push};
    VK_TRY(vkCreatePipelineLayout(device, &spec, nullptr, &layout));
    auto createPass = [&](const char* path, VkPipeline& out) -> VkResult {
        Shader shader{device};
        VK_TRY(shader.load(path));
        const VkComputePipelineCreateInfo info{
            .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage  = {.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                       .stage  = compute,
                       .module = shader.module,
                       .pName  = "main"},
            .layout = layout};
        return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &out);
    };
    VK_TRY(createPass("probe_rays.comp.spv", pipeline));
    VK_TRY(createPass("probe_skin.comp.spv", skin));
    VK_TRY(createPass("probe_place.comp.spv", place));
    VK_TRY(createPass("probe_light.comp.spv", light));
    return createPass("probe_blend.comp.spv", blend);
}

RayFrame::~RayFrame() {
    if (pool_) vkDestroyDescriptorPool(pipeline_.device, pool_, nullptr);
}

VkResult RayFrame::bind(std::span<const VkDescriptorImageInfo> textures) {
    const auto device = pipeline_.device;
    if (textures.size() > pipeline_.textureLimit) return VK_ERROR_FEATURE_NOT_PRESENT;
    auto same = [](auto a, auto b) {
        return a.imageView == b.imageView && a.sampler == b.sampler &&
               a.imageLayout == b.imageLayout;
    };
    if (boundBytes_ == stats.hit_bytes && std::ranges::equal(boundTextures_, textures, same))
        return VK_SUCCESS;
    boundBytes_ = 0;
    if (!set_ || textures.size() > textureCapacity_) {
        if (pool_) vkDestroyDescriptorPool(device, pool_, nullptr);
        pool_ = {};
        set_  = {};
        textureCapacity_ =
            std::min(pipeline_.textureLimit, std::bit_ceil(uint32_t(textures.size())));
        const VkDescriptorPoolSize sizes[]{
            {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, textureCapacity_}};
        const VkDescriptorPoolCreateInfo spec{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = 1,
            .poolSizeCount = uint32_t(std::size(sizes)),
            .pPoolSizes    = sizes};
        VK_TRY(vkCreateDescriptorPool(device, &spec, nullptr, &pool_));
        const VkDescriptorSetVariableDescriptorCountAllocateInfo count{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO,
            .descriptorSetCount = 1,
            .pDescriptorCounts  = &textureCapacity_};
        const VkDescriptorSetAllocateInfo alloc{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .pNext              = &count,
            .descriptorPool     = pool_,
            .descriptorSetCount = 1,
            .pSetLayouts        = &pipeline_.setLayout};
        VK_TRY(vkAllocateDescriptorSets(device, &alloc, &set_));
    }
    const VkWriteDescriptorSetAccelerationStructureKHR top{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1,
        .pAccelerationStructures    = &top_->handle};
    const VkDescriptorBufferInfo input{objects.handle, 0, objects.capacity};
    const VkDescriptorBufferInfo output{hits->handle, 0, stats.hit_bytes};
    // Every allocated descriptor is initialized even on a smaller follow-up scene.
    std::vector<VkDescriptorImageInfo> images(textures.begin(), textures.end());
    images.resize(textureCapacity_, textures.front());
    const VkWriteDescriptorSet writes[]{
        {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .pNext           = &top,
         .dstSet          = set_,
         .dstBinding      = 0,
         .descriptorCount = 1,
         .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet          = set_,
         .dstBinding      = 1,
         .descriptorCount = 1,
         .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo     = &input},
        {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet          = set_,
         .dstBinding      = 2,
         .descriptorCount = 1,
         .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo     = &output},
        {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet          = set_,
         .dstBinding      = 3,
         .descriptorCount = textureCapacity_,
         .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .pImageInfo      = images.data()}};
    vkUpdateDescriptorSets(device, uint32_t(std::size(writes)), writes, 0, nullptr);
    boundTextures_.assign(textures.begin(), textures.end());
    boundBytes_               = stats.hit_bytes;
    stats.descriptors_updated = true;
    return VK_SUCCESS;
}

void RayFrame::trace(VkCommandBuffer cmd) const {
    dispatch(cmd, pipeline_.pipeline, parameters_);
}
void RayFrame::illuminate(VkCommandBuffer cmd, VkDescriptorSet frame, const Buffer& palette) const {
    auto params = parameters_;
    if (stats.posed_meshes) params.palette = palette.address();
    // The control still blends 97% history. Disable only the hit shader's read.
    if (!stats.feedback_enabled) {
        params.previous      = 0;
        params.historyWeight = 0.f;
    }
    dispatch(cmd, pipeline_.light, params, frame);
}
void RayFrame::blend(VkCommandBuffer cmd, VkDescriptorSet frame) const {
    dispatch(cmd, pipeline_.blend, parameters_, frame);
}
void RayFrame::dispatch(VkCommandBuffer cmd, VkPipeline pipeline, const Parameters& params,
                        VkDescriptorSet frame) const {
    static_assert(sizeof(Parameters) == 128 && offsetof(Parameters, locations) == 112 &&
                  offsetof(Parameters, flags) == 120 && offsetof(Parameters, level) == 124 &&
                  offsetof(Parameters, positions) == 56 && offsetof(Parameters, directions) == 48 &&
                  offsetof(Parameters, counts) == 16 && offsetof(Parameters, pass) == 32 &&
                  offsetof(Parameters, materials) == 64 &&
                  offsetof(Parameters, observations) == 80 &&
                  offsetof(Parameters, historyWeight) == 104);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    const VkDescriptorSet sets[]{set_, frame};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_.layout, 0,
                            frame ? 2u : 1u, sets, 0, nullptr);
    // Levels write disjoint ranges. Keep one descriptor set and the 128-byte
    // push constant layout, including for trace-only requests without a UBO.
    const auto per  = settings_.grid.cells_per_level();
    const auto rows = (per + 65534u) / 65535u;
    auto block      = params;
    if (settings_.grid.scrolling()) block.flags |= 4u;
    for (uint32_t i = 0; i < settings_.grid.levels; ++i) {
        const auto part = settings_.grid.level(i);
        block.level     = i;
        block.origin    = settings_.grid.scrolling() ? part.first_cell() : part.origin;
        block.spacing   = part.spacing;
        vkCmdPushConstants(cmd, pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(block),
                           &block);
        vkCmdDispatch(cmd, (per + rows - 1) / rows, rows, 1);
    }
}
void RayFrame::copy(VkCommandBuffer cmd) const {
    const VkBufferCopy region{0, 0, stats.hit_bytes + stats.direction_bytes};
    vkCmdCopyBuffer(cmd, hits->handle, readback.handle, 1, &region);
    if (stats.classified) {
        const VkBufferCopy states{countBytes, region.size, captureBytes() - region.size};
        vkCmdCopyBuffer(cmd, locations.handle, readback.handle, 1, &states);
    }
}
VkResult RayFrame::read(engine::ProbeRayCapture& output) const {
    using Hit = engine::ProbeRayHit;
    static_assert(sizeof(Hit) == 48 && offsetof(Hit, distance) == 12 &&
                  offsetof(Hit, draw_index) == 16 && offsetof(Hit, u) == 32 &&
                  offsetof(Hit, front_face) == 40 && std::is_trivially_copyable_v<Hit>);
    engine::ProbeRayCapture result;
    result.hits.resize(stats.hit_bytes / sizeof(Hit));
    result.directions.resize(result.hits.size());
    if (stats.classified) result.placements.resize(stats.probes);
    void* data{};
    VK_TRY(vkMapMemory(pipeline_.device, readback.memory, 0, captureBytes(), 0, &data));
    std::memcpy(result.hits.data(), data, stats.hit_bytes);
    std::memcpy(result.directions.data(), static_cast<const std::byte*>(data) + stats.hit_bytes,
                stats.direction_bytes);
    if (stats.classified)
        std::memcpy(result.placements.data(),
                    static_cast<const std::byte*>(data) + stats.hit_bytes + stats.direction_bytes,
                    result.placements.size() * sizeof(engine::ProbePlacement));
    vkUnmapMemory(pipeline_.device, readback.memory);
    output = std::move(result);
    return VK_SUCCESS;
}
}  // namespace gpu
