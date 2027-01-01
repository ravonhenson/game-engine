#include "vulkan/resources.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>
#include <utility>

#include "assets/mesh.h"
#include "engine/probe_rays.h"
#include "vulkan/check.h"
#include "vulkan/environment.h"
#include "vulkan/local_shadows.h"
#include "vulkan/ray_queries.h"

namespace gpu {
struct ProbeLevel {
    engine::Vec3 origin;
    float spacing;
    engine::ProbeShift shift;
    alignas(16) engine::Vec3 border;
};
static_assert(sizeof(ProbeLevel) == 48 && offsetof(ProbeLevel, shift) == 16 &&
              offsetof(ProbeLevel, border) == 32 && sizeof(engine::ProbeChanges::Region) == 48 &&
              offsetof(engine::ProbeChanges::Region, sources) == 32);
struct FrameUniforms {
    engine::Mat4 viewProjection;
    float eye[4], lightPosition[4], intensity[4], sun[4], radiance[4], options[4];
    engine::EffectParameters parameters;
    float shadowCenter[4];
    uint32_t frameInfo[4];
    ClusterUniforms clusters;
    TemporalUniforms temporal;
    float probeOrigin[4];
    uint32_t probeGrid[4];
    uint32_t probeInfo[4];
    float probeCaps[4];
    ProbeLevel probeLevels[engine::ProbeGrid::max_levels];
    engine::ProbeChanges::Region probeRegions[engine::ProbeChanges::capacity];
    float probeFocus[4], probeResponse[4];
    LocalShadowUniforms local;
};
static_assert(
    offsetof(FrameUniforms, parameters) == 160 && offsetof(FrameUniforms, shadowCenter) == 288 &&
    offsetof(FrameUniforms, frameInfo) == 304 && offsetof(FrameUniforms, clusters) == 320 &&
    offsetof(FrameUniforms, temporal) == 368 && offsetof(FrameUniforms, probeOrigin) == 464 &&
    offsetof(FrameUniforms, probeGrid) == 480 && offsetof(FrameUniforms, probeInfo) == 496 &&
    offsetof(FrameUniforms, probeLevels) == 528 && offsetof(FrameUniforms, probeRegions) == 816 &&
    offsetof(FrameUniforms, probeFocus) == 1584 && offsetof(FrameUniforms, probeResponse) == 1600 &&
    offsetof(FrameUniforms, local) == 1616 && sizeof(FrameUniforms) == 5744);
static_assert(sizeof(Object) == 128);

void Allocation::release(VkDevice device) {
    if (!memory) return;
    vkFreeMemory(device, memory, nullptr);
    counters->release(size);
    memory = {};
}
Buffer::~Buffer() {
    reset();
}
VkDeviceAddress Buffer::address() const {
    const VkBufferDeviceAddressInfo info{.sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                         .buffer = handle};
    return vkGetBufferDeviceAddress(device, &info);
}
void Buffer::swap(Buffer& other) noexcept {
    std::swap(static_cast<Allocation&>(*this), static_cast<Allocation&>(other));
    std::swap(device, other.device);
    std::swap(handle, other.handle);
    std::swap(capacity, other.capacity);
}
void Buffer::reset() {
    if (handle) vkDestroyBuffer(device, handle, nullptr);
    release(device);
    handle   = {};
    capacity = 0;
}
VkResult Buffer::write(const void* data, VkDeviceSize size) {
    void* mapped = nullptr;
    VK_TRY(vkMapMemory(device, memory, 0, size, 0, &mapped));
    std::memcpy(mapped, data, size);
    vkUnmapMemory(device, memory);
    return VK_SUCCESS;
}
Image::~Image() {
    reset();
}
void Image::reset() {
    if (view) vkDestroyImageView(device, view, nullptr);
    if (handle) vkDestroyImage(device, handle, nullptr);
    release(device);
    view   = {};
    handle = {};
}

VkResult Resources::allocate(Allocation& allocation, VkMemoryRequirements req,
                             VkMemoryPropertyFlags flags, bool addressable) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & flags) == flags) {
            const VkMemoryAllocateFlagsInfo address{
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
                .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
            const VkMemoryAllocateInfo info{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                            .pNext = addressable ? &address : nullptr,
                                            .allocationSize  = req.size,
                                            .memoryTypeIndex = i};
            VkDeviceMemory memory{};
            VK_TRY(vkAllocateMemory(device, &info, nullptr, &memory));
            allocation = {memory, &allocations, req.size};
            allocations.acquire(req.size);
            return VK_SUCCESS;
        }
    }
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

VkResult Resources::makeBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage,
                               bool host) {
    buffer.device   = device;
    buffer.capacity = size;
    const VkBufferCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VK_TRY(vkCreateBuffer(device, &info, nullptr, &buffer.handle));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer.handle, &req);
    const bool addressable = (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0;
    constexpr auto mapped =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    // Staging writes and CPU reads of GPU counters suffer on uncached host memory.
    // Prefer cached coherent pages when available, keeping the portable fallback.
    if (host && (usage & (VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT))) {
        const auto result =
            allocate(buffer, req, mapped | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, addressable);
        if (result == VK_SUCCESS)
            return vkBindBufferMemory(device, buffer.handle, buffer.memory, 0);
        if (result != VK_ERROR_FEATURE_NOT_PRESENT && result != VK_ERROR_OUT_OF_DEVICE_MEMORY &&
            result != VK_ERROR_OUT_OF_HOST_MEMORY)
            return result;
    }
    VK_TRY(allocate(buffer, req, host ? mapped : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, addressable));
    return vkBindBufferMemory(device, buffer.handle, buffer.memory, 0);
}
VkResult Resources::makeImage(Image& image, VkExtent2D extent, VkFormat format,
                              VkImageUsageFlags usage, uint32_t levels, bool imported) {
    image.device = device;
    image.extent = extent;
    const VkImageCreateInfo info{.sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                 .imageType   = VK_IMAGE_TYPE_2D,
                                 .format      = format,
                                 .extent      = {extent.width, extent.height, 1},
                                 .mipLevels   = levels,
                                 .arrayLayers = 1,
                                 .samples     = VK_SAMPLE_COUNT_1_BIT,
                                 .tiling      = VK_IMAGE_TILING_OPTIMAL,
                                 .usage       = usage};
    VK_TRY(vkCreateImage(device, &info, nullptr, &image.handle));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image.handle, &req);
    if (imported && req.size > textureMemory.budget - textureMemory.bytes) {
        rejectedBytes = req.size;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    VK_TRY(allocate(image, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    VK_TRY(vkBindImageMemory(device, image.handle, image.memory, 0));
    VkImageAspectFlags aspect = usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                    ? VK_IMAGE_ASPECT_DEPTH_BIT
                                    : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageViewCreateInfo view{.sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                     .image            = image.handle,
                                     .viewType         = VK_IMAGE_VIEW_TYPE_2D,
                                     .format           = format,
                                     .subresourceRange = {aspect, 0, levels, 0, 1}};
    return vkCreateImageView(device, &view, nullptr, &image.view);
}

VkResult Resources::init(VkCommandBuffer cmd, uint32_t frameCount, const assets::Panorama* panorama,
                         bool indexedTextures) {
    VkPhysicalDeviceFeatures features{};
    vkGetPhysicalDeviceFeatures(physical, &features);
    bcSupported = features.textureCompressionBC;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical, &props);
    maxStorageBytes = props.limits.maxStorageBufferRange;
    maxLights       = maxStorageBytes / 64;  // Four vec4s per light in frame.glsl.
    VkDescriptorSetLayoutBinding bindings[15]{};
    for (unsigned i = 0; i < std::size(bindings); ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                       VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = assets::map_count,
        .pBindings    = bindings};
    VK_TRY(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout));
    if (indexedTextures) {
        auto array            = bindings[0];
        array.descriptorCount = texturePageDescriptors;
        const VkDescriptorSetLayoutCreateInfo spec{
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1,
            .pBindings    = &array};
        VK_TRY(vkCreateDescriptorSetLayout(device, &spec, nullptr, &indexedLayout));
    }
    // Separate compute layout keeps culling and lighting storage bindings independent.
    for (uint32_t i : {7u, 8u, 14u})
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
                       nullptr};
    layoutInfo.bindingCount = std::size(bindings);
    bindings[0]             = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    // Probe hit lighting reads the frame, sky and complete point/spot table.
    if (rayQueries)
        for (uint32_t i : {0u, 2u, 7u})
            bindings[i].stageFlags |= VK_SHADER_STAGE_COMPUTE_BIT;
    VK_TRY(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &frameLayout));
    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, frameCount},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, frameCount * uint32_t(11 + assets::map_count)},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, frameCount * 3}};
    const VkDescriptorPoolCreateInfo poolInfo{
        .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets       = 2 * frameCount,
        .poolSizeCount = 3,
        .pPoolSizes    = sizes};
    VK_TRY(vkCreateDescriptorPool(device, &poolInfo, nullptr, &framePool));
    VkSamplerCreateInfo sampleInfo{.sType      = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                   .magFilter  = VK_FILTER_LINEAR,
                                   .minFilter  = VK_FILTER_LINEAR,
                                   .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
                                   .maxLod     = VK_LOD_CLAMP_NONE};
    // Oblique surfaces cover many texels along one axis. Keep the other
    // axis sharp on devices with anisotropic texture filtering.
    if (features.samplerAnisotropy) {
        sampleInfo.anisotropyEnable = VK_TRUE;
        sampleInfo.maxAnisotropy    = std::min(8.f, props.limits.maxSamplerAnisotropy);
    }
    VK_TRY(vkCreateSampler(device, &sampleInfo, nullptr, &sampler));
    sampleInfo.anisotropyEnable = VK_FALSE;
    sampleInfo.magFilter = sampleInfo.minFilter = VK_FILTER_NEAREST;
    sampleInfo.mipmapMode                       = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampleInfo.maxLod                           = 0;
    sampleInfo.addressModeU = sampleInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_TRY(vkCreateSampler(device, &sampleInfo, nullptr, &nearest));

    // The two built-in images are ready when open returns. Neither touches the draw buffer.
    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK_TRY(vkBeginCommandBuffer(cmd, &begin));
    Buffer whiteSource, skySource;
    const uint32_t pixel = 0xffffffff;
    VK_TRY(stageImage(cmd, whiteSource, white, {1, 1}, VK_FORMAT_R8G8B8A8_UNORM, &pixel,
                      sizeof(pixel)));
    analyticSky = panorama == nullptr;
    auto sky    = bake_environment(panorama);
    VK_TRY(stageImage(cmd, skySource, environment,
                      {skyWidth(panorama), skyWidth(panorama) / 2 * skyBands}, hdrFormat,
                      sky.data(), sky.size() * sizeof(uint16_t)));
    VK_TRY(vkEndCommandBuffer(cmd));
    const VkCommandBufferSubmitInfo copy{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                         .commandBuffer = cmd};
    const VkSubmitInfo2 submit{.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                               .commandBufferInfoCount = 1,
                               .pCommandBufferInfos    = &copy};
    const VkFenceCreateInfo info{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence ready{};
    VK_TRY(vkCreateFence(device, &info, nullptr, &ready));
    auto result = vkQueueSubmit2(queue, 1, &submit, ready);
    if (result == VK_SUCCESS) result = vkWaitForFences(device, 1, &ready, VK_TRUE, UINT64_MAX);
    vkDestroyFence(device, ready, nullptr);
    return result;
}

VkResult Resources::initFrame(FrameResources& frame) {
    VK_TRY(makeBuffer(frame.camera, sizeof(FrameUniforms),
                      VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      true));
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool     = framePool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &frameLayout};
    VK_TRY(vkAllocateDescriptorSets(device, &alloc, &frame.frameSet));
    // The temporal fullscreen pass borrows the unused material layout. Keep
    // the fragment stage within the minimum limit of 16 sampled images.
    auto mask        = alloc;
    mask.pSetLayouts = &layout;
    return vkAllocateDescriptorSets(device, &mask, &frame.confidenceSet);
}

VkResult Resources::bindProbes(FrameResources& frame,
                               const std::shared_ptr<const engine::ProbeVolume>& volume,
                               const std::shared_ptr<ProbeUpload>& live) {
    // Only the owner of this retired slot changes its descriptor. Both slots
    // can reference the same immutable, device-local upload while in flight.
    if (volume && live) return VK_ERROR_INITIALIZATION_FAILED;
    const bool same =
        volume ? frame.probes && frame.probes->source == volume : frame.probes == live;
    if (frame.probeDescriptor && same) {
        if (frame.probes && frame.probes->pending) uploadsPending = true;
        return VK_SUCCESS;
    }
    std::shared_ptr<ProbeUpload> next = live;
    if (volume) {
        next = latestProbes.lock();
        if (!next || next->source != volume) {
            const auto bytes = volume->data().size_bytes();
            if (bytes > maxStorageBytes) return VK_ERROR_FEATURE_NOT_PRESENT;
            next = std::make_shared<ProbeUpload>();
            VK_TRY(makeStorage(next->buffer, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT));
            next->source = volume;
            latestProbes = next;
        }
        if (next->pending) uploadsPending = true;
    }
    // The zero dimensions in FrameUniforms disable access to this dummy binding.
    const auto& storage = next ? next->buffer : frame.camera;
    const VkDescriptorBufferInfo info{storage.handle, 0, storage.capacity};
    const VkWriteDescriptorSet write{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .dstSet          = frame.frameSet,
                                     .dstBinding      = 14,
                                     .descriptorCount = 1,
                                     .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                     .pBufferInfo     = &info};
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    frame.probes          = std::move(next);
    frame.probeDescriptor = true;
    return VK_SUCCESS;
}

static void bindImages(VkDevice device, VkDescriptorSet set, uint32_t first,
                       std::span<const VkDescriptorImageInfo> images) {
    std::array<VkWriteDescriptorSet, 6> writes{};
    for (uint32_t i = 0; i < images.size(); ++i) {
        writes[i] = {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstSet          = set,
                     .dstBinding      = first + i,
                     .descriptorCount = 1,
                     .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     .pImageInfo      = &images[i]};
    }
    vkUpdateDescriptorSets(device, images.size(), writes.data(), 0, nullptr);
}

void Resources::bindFrame(FrameResources& frame, FrameTargets targets) {
    if (frame.targets == targets) return;
    frame.targets = targets;
    const VkDescriptorBufferInfo uniform{frame.camera.handle, 0, sizeof(FrameUniforms)};
    const VkWriteDescriptorSet write{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .dstSet          = frame.frameSet,
                                     .dstBinding      = 0,
                                     .descriptorCount = 1,
                                     .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                     .pBufferInfo     = &uniform};
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    // A statically used binding needs a valid descriptor even when a shader
    // branch skips the sample. Never bind a missing or stale attachment.
    const VkDescriptorImageInfo images[] = {
        {nearest, targets.shadow ? targets.shadow->view : white.view,
         targets.shadow ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                        : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {sampler, environment.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {nearest, targets.hdr->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {nearest, targets.depth->view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
        {sampler, targets.resolved ? targets.resolved->view : white.view,
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {nearest, targets.previous ? targets.previous->view : white.view,
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    bindImages(device, frame.frameSet, 1, images);
    const VkDescriptorImageInfo local{
        nearest, targets.localAtlas ? targets.localAtlas->view : white.view,
        targets.localAtlas ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                           : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    bindImages(device, frame.frameSet, 13, {&local, 1});
    if (targets.motion) {
        auto sample = [&](const Image* image) {
            return VkDescriptorImageInfo{nearest, image->view,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        };
        const VkDescriptorImageInfo temporal[] = {
            sample(targets.motion), sample(targets.tags),
            sample(targets.previousColor ? targets.previousColor : targets.resolved),
            sample(targets.previousMetadata ? targets.previousMetadata : targets.tags)};
        bindImages(device, frame.frameSet, 9, temporal);
        // Both temporal passes borrow the material set. Free frame binding 13
        // for the local atlas without raising the minimum sampler count.
        const VkDescriptorImageInfo resolve[] = {
            sample(targets.confidence ? targets.confidence : &white), sample(targets.filtered)};
        bindImages(device, frame.confidenceSet, 0, resolve);
    }
}
void Resources::clear() {
    for (auto pool : texturePools)
        vkDestroyDescriptorPool(device, pool, nullptr);
    texturePools.clear();
    indexedPages.clear();
    if (indexedLayout) vkDestroyDescriptorSetLayout(device, indexedLayout, nullptr);
    if (framePool) vkDestroyDescriptorPool(device, framePool, nullptr);
    framePool = {};
    if (layout) vkDestroyDescriptorSetLayout(device, layout, nullptr);
    if (frameLayout) vkDestroyDescriptorSetLayout(device, frameLayout, nullptr);
    if (sampler) vkDestroySampler(device, sampler, nullptr);
    if (nearest) vkDestroySampler(device, nearest, nullptr);
    white.reset();
    environment.reset();
    textures.clear();
    images.clear();
    meshes.clear();
    vacant.clear();
    retired.clear();
    pages          = {};
    uploadsPending = false;
}

void Resources::retire(std::unique_ptr<Mesh>& mesh) {
    if (!mesh) return;
    // No submitted commands reference a mesh whose upload is still pending.
    if (!mesh->pending.empty())
        mesh.reset();
    else
        retired.push_back({lastSubmission, std::move(mesh)});
}

MeshPage::~MeshPage() {
    if (memory) {
        --memory->pages;
        memory->capacity -= buffer.capacity;
    }
}

MeshPage::Iterator MeshPage::claim(VkDeviceSize bytes) {
    // Try the tail first. Coalesced holes handle streaming replacements.
    auto it = std::find_if(ranges.rbegin(), ranges.rend(),
                           [&](const Range& r) { return r.free && r.size >= bytes; });
    if (it == ranges.rend()) return ranges.end();
    auto range = std::prev(it.base());
    if (range->size > bytes) {
        ranges.insert(it.base(), {range->start + bytes, range->size - bytes, true});
        range->size = bytes;
    }
    range->free = false;
    ++memory->reservations;
    ++memory->live;
    memory->bytes += range->size;
    return range;
}

void MeshPage::release(Iterator range) {
    range->free = true;
    --memory->live;
    memory->bytes -= range->size;
    const auto right = std::next(range);
    if (right != ranges.end() && right->free) {
        range->size += right->size;
        ranges.erase(right);
    }
    if (range != ranges.begin() && std::prev(range)->free) {
        std::prev(range)->size += range->size;
        ranges.erase(range);
    }
}

VkResult Resources::place(Mesh& mesh, VkDeviceSize bytes) {
    // All offsets must work as both signed vertex offsets and uint32 indices.
    constexpr VkDeviceSize stride = sizeof(assets::Vertex);
    if (!bytes || bytes > VkDeviceSize(UINT32_MAX) * 4) return VK_ERROR_FEATURE_NOT_PRESENT;
    bytes       = (bytes + stride - 1) / stride * stride;
    auto& arena = pages[mesh.generated];
    std::erase_if(arena, [](const auto& p) { return p.expired(); });
    for (auto it = arena.rbegin(); it != arena.rend(); ++it) {
        auto page  = it->lock();
        auto range = page->claim(bytes);
        if (range == page->ranges.end()) continue;
        mesh.range = range;
        mesh.page  = std::move(page);
        return VK_SUCCESS;
    }
    // Grow small scenes gradually. Oversized primitives get a dedicated page.
    const auto maxSize  = mesh.generated ? 4u << 20 : 32u << 20;
    const auto target   = std::min(maxSize, (1u << 20) << std::min<size_t>(arena.size(), 5));
    auto page           = std::make_shared<MeshPage>();
    const auto capacity = std::max<VkDeviceSize>(bytes, target);
    VkBufferUsageFlags rays =
        rayQueries ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
                   : 0;
    VK_TRY(makeBuffer(page->buffer, capacity,
                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                          VK_BUFFER_USAGE_TRANSFER_DST_BIT | rays,
                      false));
    if (rayQueries) {
        page->rayAddress = page->buffer.address();
        if (!page->rayAddress) return VK_ERROR_INITIALIZATION_FAILED;
    }
    page->memory = &meshMemory;
    ++meshMemory.pages;
    meshMemory.capacity += capacity;
    page->ranges.push_back({0, capacity, true});
    arena.push_back(page);
    mesh.range = page->claim(bytes);
    mesh.page  = std::move(page);
    return VK_SUCCESS;
}

// Build once at upload. Only meshes with multiple joint indices need this
// information. A dense set of small triangles must not amplify hand motion,
// so distribute triangle area over its three vertices and their influences.
static std::shared_ptr<const JointBounds> skinBounds(const assets::Geometry& geometry,
                                                     uint32_t last) {
    using engine::Vec3;
    struct Box {
        Vec3 lo{}, hi{};
        double area{};
        bool used{};
    };
    std::vector<Box> bounds(last + 1);
    auto position = [&](uint32_t i) {
        const auto& p = geometry.vertices[i].position;
        return Vec3{p[0], p[1], p[2]};
    };
    double total = 0;
    for (size_t i = 0; i + 2 < geometry.indices.size(); i += 3) {
        const auto* triangle = &geometry.indices[i];
        if (std::max({triangle[0], triangle[1], triangle[2]}) >= geometry.vertices.size())
            return {};
        const auto a     = position(triangle[0]);
        const auto cross = engine::affine::cross(position(triangle[1]) + a * -1.f,
                                                 position(triangle[2]) + a * -1.f);
        const auto area  = std::sqrt(engine::dot(cross, cross));
        for (auto index : std::span(triangle, 3)) {
            const auto p       = position(index);
            const auto& vertex = geometry.vertices[index];
            for (size_t k = 0; k < vertex.weights.size(); ++k) {
                if (vertex.weights[k] <= 0) continue;
                auto& box = bounds[vertex.joints[k]];
                if (!box.used) {
                    box.lo = box.hi = p;
                    box.used        = true;
                } else {
                    box.lo = {std::min(box.lo.x, p.x), std::min(box.lo.y, p.y),
                              std::min(box.lo.z, p.z)};
                    box.hi = {std::max(box.hi.x, p.x), std::max(box.hi.y, p.y),
                              std::max(box.hi.z, p.z)};
                }
                const double mass = vertex.weights[k] * area;
                box.area += mass;
                total += mass;
            }
        }
    }
    auto result = std::make_shared<JointBounds>();
    for (uint32_t i = 0; i <= last; ++i) {
        const auto& b = bounds[i];
        if (b.used)
            result->push_back({(b.lo + b.hi) * .5f, (b.hi + b.lo * -1.f) * .5f, i,
                               float(total > 0 ? b.area / total : 0)});
    }
    if (!(total > 0) || !std::isfinite(total)) {
        for (auto& b : *result)
            b.share = 1.f / float(result->size());
    }
    return result->empty() ? nullptr : result;
}

VkResult Resources::upload(const assets::Geometry& geometry, bool generated, uint32_t replace) {
    auto mesh = std::make_unique<Mesh>();
    mesh->geometry_id =
        holds(replace) ? meshes[replace - 1]->geometry_id : engine::GeometryId::create();
    mesh->revision    = holds(replace) ? meshes[replace - 1]->revision + 1 : 1;
    mesh->vertexCount = static_cast<uint32_t>(geometry.vertices.size());
    mesh->generated   = generated;
    mesh->count       = geometry.indices.size();
    std::array<float, 3> lo{}, hi{};
    if (!geometry.vertices.empty()) {
        std::copy_n(geometry.vertices.front().position, 3, lo.begin());
        hi = lo;
    }
    for (const auto& v : geometry.vertices) {
        const engine::Vec3 p{v.position[0], v.position[1], v.position[2]};
        mesh->radiusSquared = std::max(mesh->radiusSquared, dot(p, p));
        for (const auto joint : v.joints)
            mesh->maxJoint = std::max(mesh->maxJoint, uint32_t(joint));
        for (size_t i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], v.position[i]);
            hi[i] = std::max(hi[i], v.position[i]);
        }
    }
    if (rayQueries && mesh->maxJoint) mesh->jointBounds = skinBounds(geometry, mesh->maxJoint);
    mesh->center  = {(lo[0] + hi[0]) * .5f, (lo[1] + hi[1]) * .5f, (lo[2] + hi[2]) * .5f};
    mesh->extent  = {(hi[0] - lo[0]) * .5f, (hi[1] - lo[1]) * .5f, (hi[2] - lo[2]) * .5f};
    const auto vb = geometry.vertices.size() * sizeof(assets::Vertex);
    const auto ib = geometry.indices.size() * sizeof(uint32_t);
    // Both imported and generated geometry use the next frame's transfer batch.
    // Only generated mesh handles can be replaced by the caller.
    static_assert(sizeof(assets::Vertex) % sizeof(uint32_t) == 0);
    VK_TRY(place(*mesh, vb + ib));
    mesh->indexOffset = mesh->range->start + vb;
    mesh->pending.resize(vb + ib);
    std::memcpy(mesh->pending.data(), geometry.vertices.data(), vb);
    std::memcpy(mesh->pending.data() + vb, geometry.indices.data(), ib);
    if (replace) {
        auto& old = meshes[replace - 1];
        retire(old);
        old = std::move(mesh);
    } else
        meshes.push_back(std::move(mesh));
    uploadsPending = true;
    return VK_SUCCESS;
}

static void copyImage(VkCommandBuffer cmd, const Buffer& staging, const Image& image,
                      VkDeviceSize offset, std::span<const assets::Mip> levels, bool rays) {
    const auto count = uint32_t(levels.size());
    VkImageMemoryBarrier barrier{.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                 .dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
                                 .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
                                 .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .image               = image.handle,
                                 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, count, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);
    std::vector<VkBufferImageCopy> copies(count);
    for (uint32_t i = 0; i < count; ++i) {
        auto& copy            = copies[i];
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
        copy.bufferOffset     = offset + levels[i].offset;
        copy.imageExtent      = {levels[i].width, levels[i].height, 1};
    }
    vkCmdCopyBufferToImage(cmd, staging.handle, image.handle, barrier.newLayout, count,
                           copies.data());
    barrier.srcAccessMask = barrier.dstAccessMask;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout     = barrier.newLayout;
    barrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            (rays ? VkPipelineStageFlags(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT) : 0u),
        0, 0, nullptr, 0, nullptr, 1, &barrier);
}

// Only the renderer's two built-in images are submitted during initialization.
VkResult Resources::stageImage(VkCommandBuffer cmd, Buffer& source, Image& image, VkExtent2D extent,
                               VkFormat format, const void* bytes, size_t size) {
    VK_TRY(makeImage(image, extent, format,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
    VK_TRY(makeBuffer(source, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true));
    VK_TRY(source.write(bytes, size));
    const assets::Mip mip{extent.width, extent.height, 0, size};
    copyImage(cmd, source, image, 0, {&mip, 1}, rayQueries);
    return VK_SUCCESS;
}

VkResult Resources::upload(const std::shared_ptr<const assets::TextureData>& pixels) {
    const auto& texture = *pixels;
    rejectedBytes       = 0;
    if (!texture.valid()) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    VkFormat format = texture.use == assets::TextureUse::color ? VK_FORMAT_R8G8B8A8_SRGB
                                                               : VK_FORMAT_R8G8B8A8_UNORM;
    switch (texture.encoding) {
        case assets::Encoding::bc1:
            format = texture.use == assets::TextureUse::color ? VK_FORMAT_BC1_RGB_SRGB_BLOCK
                                                              : VK_FORMAT_BC1_RGB_UNORM_BLOCK;
            break;
        case assets::Encoding::bc3:
            format = texture.use == assets::TextureUse::color ? VK_FORMAT_BC3_SRGB_BLOCK
                                                              : VK_FORMAT_BC3_UNORM_BLOCK;
            break;
        case assets::Encoding::bc5: format = VK_FORMAT_BC5_UNORM_BLOCK; break;
        case assets::Encoding::rgba8: break;
    }
    if (texture.encoding != assets::Encoding::rgba8) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physical, format, &props);
        constexpr auto required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                  VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                  VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if (!bcSupported || (props.optimalTilingFeatures & required) != required)
            return upload(std::make_shared<assets::TextureData>(assets::decompress(texture)));
    }
    auto image  = std::make_unique<Image>();
    image->mips = texture.layout();
    VK_TRY(makeImage(*image, {texture.width, texture.height}, format,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                     uint32_t(image->mips.size()), true));
    image->pending  = pixels;
    uploadsPending  = true;
    image->payload  = texture.bytes.size();
    image->levels   = uint32_t(image->mips.size());
    image->encoding = texture.encoding;
    for (const auto& mip : image->mips)
        image->rgba += uint64_t(mip.width) * mip.height * 4;
    auto& stats = textureMemory;
    stats.bytes += image->size;
    stats.peak_bytes = std::max(stats.peak_bytes, stats.bytes);
    stats.payload_bytes += image->payload;
    stats.rgba_bytes += image->rgba;
    stats.levels += image->levels;
    stats.compressed_images += image->encoding != assets::Encoding::rgba8;
    images.push_back(std::move(image));
    return VK_SUCCESS;
}

VkResult Resources::bindTexture(const ImageSlots& slots) {
    const size_t page = textures.size() / pageSize;
    if (page == texturePools.size()) {
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                        pageSize * assets::map_count};
        const VkDescriptorPoolCreateInfo info{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
            .maxSets       = pageSize,
            .poolSizeCount = 1,
            .pPoolSizes    = &size};
        VkDescriptorPool pool{};
        VK_TRY(vkCreateDescriptorPool(device, &info, nullptr, &pool));
        texturePools.push_back(pool);
    }
    VkDescriptorImageInfo bindings[assets::map_count]{};
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto view = slots[i] ? images[slots[i] - 1]->view : white.view;
        bindings[i]     = {sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool     = texturePools[page],
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &layout};
    VkDescriptorSet set{};
    VK_TRY(vkAllocateDescriptorSets(device, &alloc, &set));
    bindImages(device, set, 0, bindings);
    const bool normalXY = slots[1] && images[slots[1] - 1]->encoding == assets::Encoding::bc5;
    // Never update descriptors referenced by a submitted frame. Only the
    // incomplete final page needs replacing if another texture is appended.
    if (indexedPages.size() > textures.size() / texturePageWidth) indexedPages.pop_back();
    textures.push_back({set, slots[1] != 0, normalXY, slots});
    return VK_SUCCESS;
}

VkResult Resources::texturePages(TexturePages& frame) {
    if (!indexedLayout) return VK_SUCCESS;
    while (indexedPages.size() * texturePageWidth < textures.size()) {
        auto page    = std::make_shared<TexturePage>();
        page->device = device;
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                        texturePageDescriptors};
        const VkDescriptorPoolCreateInfo pool{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = 1,
            .poolSizeCount = 1,
            .pPoolSizes    = &size};
        VK_TRY(vkCreateDescriptorPool(device, &pool, nullptr, &page->pool));
        const VkDescriptorSetAllocateInfo alloc{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = page->pool,
            .descriptorSetCount = 1,
            .pSetLayouts        = &indexedLayout};
        VK_TRY(vkAllocateDescriptorSets(device, &alloc, &page->set));
        std::array<VkDescriptorImageInfo, texturePageDescriptors> maps;
        const auto first = indexedPages.size() * texturePageWidth;
        for (size_t i = 0; i < maps.size(); ++i) {
            const auto index = first + i / assets::map_count;
            const auto image =
                index < textures.size() ? textures[index].maps[i % assets::map_count] : 0;
            maps[i] = {sampler, image ? images[image - 1]->view : white.view,
                       VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        const VkWriteDescriptorSet write{
            .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet          = page->set,
            .descriptorCount = texturePageDescriptors,
            .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo      = maps.data()};
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        indexedPages.push_back(std::move(page));
    }
    frame = indexedPages;
    return VK_SUCCESS;
}

// Meshes and images share the current slot's upload buffer.
// Staging offsets must be aligned to the texel block size, up to 16 bytes for BC.
static VkDeviceSize imageOffset(VkDeviceSize bytes) {
    return (bytes + 15) & ~VkDeviceSize(15);
}
VkResult Resources::recordUploads(VkCommandBuffer cmd, FrameResources& frame) {
    auto& staging         = frame.staging;
    auto& stagingCapacity = frame.stagingCapacity;
    if (!uploadsPending) return VK_SUCCESS;
    VkDeviceSize bytes = 0;
    bool imported      = false;
    for (const auto& mesh : meshes)
        if (mesh && !mesh->pending.empty()) {
            bytes += mesh->pending.size();
            imported |= !mesh->generated;
        }
    for (const auto& image : images)
        if (image->pending) {
            bytes    = imageOffset(bytes) + image->payload;
            imported = true;
        }
    const bool probeUpload = frame.probes && frame.probes->pending;
    if (probeUpload) {
        bytes    = imageOffset(bytes) + frame.probes->buffer.capacity;
        imported = true;
    }
    if (!bytes) {
        uploadsPending = false;
        return VK_SUCCESS;
    }
    if (bytes > stagingCapacity) {
        Buffer next;
        const auto size = imported ? bytes : std::bit_ceil(bytes);
        VK_TRY(makeBuffer(next, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true));
        staging.swap(next);
        stagingCapacity = size;
        // Do not retain a potentially scene-sized allocation after loading.
        frame.transientStaging = imported;
    }
    void* mapped = nullptr;
    VK_TRY(vkMapMemory(device, staging.memory, 0, bytes, 0, &mapped));
    // An indexed draw can address the entire bound page. Order later writes to
    // free ranges after vertex fetches from earlier submissions on this queue.
    const VkPipelineStageFlags rayConsumers =
        rayQueries ? VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                   : 0;
    if (lastSubmission)
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | rayConsumers,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
    VkDeviceSize offset = 0;
    for (const auto& mesh : meshes) {
        if (!mesh || mesh->pending.empty()) continue;
        const auto size = mesh->pending.size();
        std::memcpy(static_cast<std::byte*>(mapped) + offset, mesh->pending.data(), size);
        VkBufferCopy copy{offset, mesh->range->start, size};
        vkCmdCopyBuffer(cmd, staging.handle, mesh->page->buffer.handle, 1, &copy);
        offset += size;
    }
    for (const auto& image : images) {
        if (!image->pending) continue;
        offset = imageOffset(offset);
        std::memcpy(static_cast<std::byte*>(mapped) + offset, image->pending->bytes.data(),
                    image->payload);
        copyImage(cmd, staging, *image, offset, image->mips, rayQueries);
        offset += image->payload;
    }
    if (probeUpload) {
        offset          = imageOffset(offset);
        const auto data = frame.probes->source->data();
        std::memcpy(static_cast<std::byte*>(mapped) + offset, data.data(), data.size_bytes());
        const VkBufferCopy copy{offset, 0, data.size_bytes()};
        vkCmdCopyBuffer(cmd, staging.handle, frame.probes->buffer.handle, 1, &copy);
    }
    vkUnmapMemory(device, staging.memory);
    const VkMemoryBarrier barrier{
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask =
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
            (probeUpload || rayQueries ? VkAccessFlags(VK_ACCESS_SHADER_READ_BIT) : 0u)};
    const auto consumers =
        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | rayConsumers |
        (probeUpload ? VkPipelineStageFlags(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT) : 0u);
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, consumers, 0, 1, &barrier, 0, nullptr,
                         0, nullptr);
    return VK_SUCCESS;
}
void Resources::submitted(uint64_t submission, const FrameResources& frame) {
    lastSubmission = submission;
    if (!uploadsPending) return;
    uploadsPending = false;
    ++uploads.batches;
    if (frame.probes && frame.probes->pending) {
        frame.probes->pending = false;
        ++uploads.probe_volumes;
        uploads.bytes += frame.probes->buffer.capacity;
    }
    for (auto& mesh : meshes)
        if (mesh && !mesh->pending.empty()) {
            ++uploads.meshes;
            uploads.bytes += mesh->pending.size();
            std::vector<std::byte>().swap(mesh->pending);
        }
    for (auto& image : images)
        if (image->pending) {
            ++uploads.images;
            uploads.bytes += image->payload;
            image->pending.reset();
            std::vector<assets::Mip>().swap(image->mips);
        }
}

void Resources::freeRetired(uint64_t completed) {
    // Limit driver deallocation work during a terrain streaming burst.
    using Clock      = std::chrono::steady_clock;
    const auto start = Clock::now();
    while (!retired.empty() && retired.front().after <= completed &&
           Clock::now() - start < std::chrono::milliseconds(1))
        retired.pop_front();
}

VkResult Resources::discardAfter(engine::profile::ResidentAssets keep) {
    // Imports only append handles. Drop whole trailing pools and release
    // the suffix of the one page that can still contain live materials.
    const size_t pages = (keep.texture_sets + pageSize - 1) / pageSize;
    while (texturePools.size() > pages) {
        vkDestroyDescriptorPool(device, texturePools.back(), nullptr);
        texturePools.pop_back();
    }
    const auto end = std::min(textures.size(), pages * pageSize);
    if (keep.texture_sets < end) {
        std::array<VkDescriptorSet, pageSize> sets;
        uint32_t count = 0;
        for (size_t i = keep.texture_sets; i < end; ++i)
            sets[count++] = textures[i].set;
        VK_TRY(vkFreeDescriptorSets(device, texturePools.back(), count, sets.data()));
    }
    if (keep.texture_sets < textures.size() &&
        indexedPages.size() > keep.texture_sets / texturePageWidth)
        indexedPages.resize(keep.texture_sets / texturePageWidth);
    textures.resize(keep.texture_sets);
    if (keep == engine::profile::ResidentAssets{}) {
        retired.clear();
        uploadsPending = false;
    }
    while (images.size() > keep.images) {
        const auto& image = *images.back();
        textureMemory.bytes -= image.size;
        textureMemory.payload_bytes -= image.payload;
        textureMemory.rgba_bytes -= image.rgba;
        textureMemory.levels -= image.levels;
        textureMemory.compressed_images -= image.encoding != assets::Encoding::rgba8;
        images.pop_back();
    }
    meshes.resize(keep.meshes);
    std::erase_if(vacant, [&](auto id) { return id > keep.meshes; });
    return VK_SUCCESS;
}

// Use the same half-pixel guard for CPU and GPU visibility, independent of
// the current jitter phase. Depth tests use the exact raster sample positions.
engine::Frustum TemporalUniforms::visibility(const engine::Camera& camera, float aspect,
                                             bool temporal) const {
    const float guard = temporal ? 1.f + 1.f / std::min(jitter[2], jitter[3]) : 1.f;
    return engine::Frustum(engine::view_projection(camera.position, camera.yaw, camera.pitch,
                                                   aspect, camera.nearest, camera.farthest,
                                                   camera.focal_length / guard));
}

engine::Mat4 TemporalUniforms::projection(const engine::Camera& camera, float aspect) const {
    auto result = engine::view_projection(camera.position, camera.yaw, camera.pitch, aspect,
                                          camera.nearest, camera.farthest, camera.focal_length);
    for (size_t i = 0; i < 16; i += 4)
        for (size_t axis = 0; axis < 2; ++axis)
            result[i + axis] += 2 * jitter[axis] / jitter[axis + 2] * result[i + 3];
    return result;
}

// Column-major projection * view. Vulkan depth is [0,1], screen Y points down.
VkResult Resources::updateCamera(Buffer& camera, const engine::Camera& eye, float aspect,
                                 engine::PointLight light, const engine::Lighting& lighting,
                                 bool historyValid, const ClusterUniforms& clusters,
                                 const TemporalUniforms& temporal, const RayFrame* live,
                                 const LocalShadowUniforms& local) {
    FrameUniforms frame{
        temporal.projection(eye, aspect),
        {eye.position.x, eye.position.y, eye.position.z, 1},
        {light.position.x, light.position.y, light.position.z, light.range},
        {light.intensity.x, light.intensity.y, light.intensity.z, float(lighting.points.size())},
        {lighting.sun_direction.x, lighting.sun_direction.y, lighting.sun_direction.z,
         lighting.environment},
        {lighting.sun_radiance.x, lighting.sun_radiance.y, lighting.sun_radiance.z,
         lighting.exposure},
        {lighting.shadows ? 1.f : 0.f, lighting.shadow_extent,
         lighting.shadow_extent * (48.f / 13.f),
         lighting.shadow_passes() > 1 ? shadowSize * .5f : 0.f},
        lighting.parameters,
        {lighting.shadow_center.x, lighting.shadow_center.y, lighting.shadow_center.z,
         light.radius > 0 ? light.radius * light.radius : 1.f},
        {historyValid ? 1u : 0u, light.light_id.value, lighting.sun_id.value,
         uint32_t(lighting.points.size() + lighting.spots.size())},
        clusters,
        temporal,
        {},
        {}};
    // The temporal pass also uses the clip distances when no light grid was built.
    frame.clusters.depth[0] = eye.nearest;
    frame.clusters.depth[1] = eye.farthest;
    const auto* rays        = lighting.probe_rays;
    if (lighting.probes || (rays && rays->update)) {
        const auto& grid     = lighting.probes ? lighting.probes->grid() : rays->settings.grid;
        frame.probeOrigin[0] = grid.origin.x;
        frame.probeOrigin[1] = grid.origin.y;
        frame.probeOrigin[2] = grid.origin.z;
        frame.probeOrigin[3] = grid.spacing;
        std::copy(grid.counts.begin(), grid.counts.end(), frame.probeGrid);
        if (grid.focus) {
            frame.probeFocus[0] = grid.focus->x;
            frame.probeFocus[1] = grid.focus->y;
            frame.probeFocus[2] = grid.focus->z;
            frame.probeFocus[3] = 1;
        }
        frame.probeInfo[0] = grid.levels;
        frame.probeInfo[1] = grid.cells_per_level();
        for (uint32_t i = 0; i < grid.levels; ++i) {
            const auto part      = grid.level(i);
            frame.probeLevels[i] = {
                grid.scrolling() ? part.first_cell() : part.origin, part.spacing,
                live ? live->overlap.shifts[i] : engine::ProbeShift{}, part.border_shift()};
        }
        if (live) {
            const auto& changes    = live->changes;
            const auto regions     = changes.regions();
            frame.probeInfo[2]     = uint32_t(changes.adaptive);
            frame.probeInfo[3]     = uint32_t(regions.size());
            frame.probeCaps[0]     = changes.global().light;
            frame.probeCaps[1]     = changes.global().distance;
            frame.probeCaps[2]     = engine::ProbeHistoryLength::limit;
            frame.probeCaps[3]     = engine::ProbeHistoryLength::recovery_frames;
            frame.probeResponse[0] = changes.global().sources;
            frame.probeResponse[1] = changes.global_travel();
            frame.probeResponse[2] = engine::ProbeChanges::light_cells;
            frame.probeResponse[3] = engine::ProbeChanges::distance_cells;
            std::copy(regions.begin(), regions.end(), frame.probeRegions);
        }
    }
    frame.probeGrid[3] = uint32_t(lighting.lighting_view);
    frame.local        = local;
    return camera.write(&frame, sizeof(frame));
}
MaterialData Resources::material(const engine::Material& mat, uint32_t effect, bool instanced,
                                 bool emissiveParameters) const {
    const auto& texture = textures[mat.texture.id - 1];
    // Keep the object within Vulkan's 128-byte push constant guarantee. The
    // built-in PBR pass and opt-in effects use the parameters for emissive RGB.
    const bool glow   = emissiveParameters && mat.emissive != engine::Vec3{};
    const auto params = glow ? mat.emissive : mat.parameters;
    auto flags        = uint32_t(instanced) | (uint32_t(texture.normalXY) << 1) |
                 (uint32_t(mat.vertex_colors) << 2) | (uint32_t(glow) << 3) |
                 (uint32_t(mat.unlit) << 4);
    // The upper 24 bits hold two 12-bit UNORMs, shared with opacity.glsl.
    // 4094 represents one exactly and 4095 means a cutoff above one.
    if (mat.alpha.mode != engine::AlphaMode::opaque) {
        const auto encode = [](float v) { return v > 1.f ? 4095u : uint32_t(v * 4094.f + .5f); };
        flags |= uint32_t(mat.alpha.mode) << 5 | encode(mat.alpha.factor) << 8 |
                 encode(mat.alpha.cutoff) << 20;
    }
    return {{mat.tint.x, mat.tint.y, mat.tint.z, mat.emission},
            {mat.tiling, mat.metallic, mat.roughness, mat.occlusion_strength},
            {texture.hasNormal ? mat.normal_scale : 0.f, params.x, params.y, params.z},
            flags,
            mat.material_id.value,
            mat.texture.id,
            effect};
}

void Resources::draw(VkCommandBuffer cmd, VkPipelineLayout pipelineLayout, const engine::Draw& item,
                     Batch batch) {
    const auto& mesh    = *meshes[item.mesh.id - 1];
    const auto& texture = textures[item.material.texture.id - 1];
    const auto data     = material(item.material, 0, batch.enabled, batch.emissiveParameters);
    const Object object{
        item.matrix(),
        data.tint,
        data.parameters,
        data.maps,
        {data.flags, batch.enabled ? batch.base : item.object_id.value,
         batch.enabled ? batch.joints : item.mesh.geometry_id.value, batch.selector}};
    vkCmdBindVertexBuffers(cmd, 0, 1, &mesh.page->buffer.handle, &mesh.range->start);
    vkCmdBindIndexBuffer(cmd, mesh.page->buffer.handle, mesh.indexOffset, VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1,
                            &texture.set, 0, nullptr);
    vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(object), &object);
    if (batch.indirect)
        vkCmdDrawIndexedIndirect(cmd, batch.indirect, batch.offset, 1,
                                 sizeof(VkDrawIndexedIndirectCommand));
    else if (batch.individual) {
        for (uint32_t i = 0; i < batch.count; ++i)
            vkCmdDrawIndexed(cmd, mesh.count, 1, 0, 0, i);
    } else
        vkCmdDrawIndexed(cmd, mesh.count, batch.count, 0, 0, 0);
}
}  // namespace gpu
