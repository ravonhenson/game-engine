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
    if (skin) vkDestroyPipeline(device, skin, nullptr);
    if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
    if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
    if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
}
VkResult RayPipeline::init(VkDevice logical, VkPhysicalDevice physical) {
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
    // Only base-color images actually used by nonopaque placements need entries.
    textureLimit =
        std::min({4096u, limits.maxPerStageDescriptorSamplers, limits.maxDescriptorSetSamplers,
                  limits.maxPerStageDescriptorSampledImages, limits.maxDescriptorSetSampledImages,
                  limits.maxPerStageResources - 3u});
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
    const VkPushConstantRange push{compute, 0, 64};
    const VkPipelineLayoutCreateInfo spec{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .setLayoutCount         = 1,
                                          .pSetLayouts            = &setLayout,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges    = &push};
    VK_TRY(vkCreatePipelineLayout(device, &spec, nullptr, &layout));
    Shader shader{device};
    VK_TRY(shader.load("probe_rays.comp.spv"));
    VkComputePipelineCreateInfo info{
        .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage  = {.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage  = compute,
                   .module = shader.module,
                   .pName  = "main"},
        .layout = layout};
    VK_TRY(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
    Shader deformation{device};
    VK_TRY(deformation.load("probe_skin.comp.spv"));
    info.stage.module = deformation.module;
    return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &skin);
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
    const VkDescriptorBufferInfo output{hits.handle, 0, stats.hit_bytes};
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
    static_assert(sizeof(Parameters) == 64 && offsetof(Parameters, positions) == 56 &&
                  offsetof(Parameters, directions) == 48 && offsetof(Parameters, counts) == 16 &&
                  offsetof(Parameters, pass) == 32);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_.pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_.layout, 0, 1, &set_, 0,
                            nullptr);
    vkCmdPushConstants(cmd, pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(parameters_),
                       &parameters_);
    // Split large grids across two dimensions within Vulkan's guaranteed limits.
    const auto rows = (stats.probes + 65534u) / 65535u;
    vkCmdDispatch(cmd, (stats.probes + rows - 1) / rows, rows, 1);
}
void RayFrame::copy(VkCommandBuffer cmd) const {
    const VkBufferCopy region{0, 0, captureBytes()};
    vkCmdCopyBuffer(cmd, hits.handle, readback.handle, 1, &region);
}
VkResult RayFrame::read(engine::ProbeRayCapture& output) const {
    using Hit = engine::ProbeRayHit;
    static_assert(sizeof(Hit) == 48 && offsetof(Hit, distance) == 12 &&
                  offsetof(Hit, draw_index) == 16 && offsetof(Hit, u) == 32 &&
                  offsetof(Hit, front_face) == 40 && std::is_trivially_copyable_v<Hit>);
    engine::ProbeRayCapture result;
    result.hits.resize(stats.hit_bytes / sizeof(Hit));
    result.directions.resize(result.hits.size());
    void* data{};
    VK_TRY(vkMapMemory(pipeline_.device, readback.memory, 0, captureBytes(), 0, &data));
    std::memcpy(result.hits.data(), data, stats.hit_bytes);
    std::memcpy(result.directions.data(), static_cast<const std::byte*>(data) + stats.hit_bytes,
                captureBytes() - stats.hit_bytes);
    vkUnmapMemory(pipeline_.device, readback.memory);
    output = std::move(result);
    return VK_SUCCESS;
}
}  // namespace gpu
