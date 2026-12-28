#include "vulkan/resources.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>

#include "assets/mesh.h"
#include "vulkan/check.h"
#include "vulkan/environment.h"

namespace gpu {
struct FrameUniforms {
    engine::Mat4 viewProjection;
    float eye[4], lightPosition[4], intensity[4], sun[4], radiance[4], options[4];
    engine::EffectParameters parameters;
};
static_assert(offsetof(FrameUniforms, parameters) == 160 && sizeof(FrameUniforms) == 288);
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
void Buffer::swap(Buffer& other) noexcept {
    std::swap(static_cast<Allocation&>(*this), static_cast<Allocation&>(other));
    std::swap(device, other.device);
    std::swap(handle, other.handle);
}
void Buffer::reset() {
    if (handle) vkDestroyBuffer(device, handle, nullptr);
    release(device);
    handle = {};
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
                             VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & flags) == flags) {
            const VkMemoryAllocateInfo info{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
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
    buffer.device = device;
    const VkBufferCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VK_TRY(vkCreateBuffer(device, &info, nullptr, &buffer.handle));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer.handle, &req);
    VK_TRY(allocate(buffer, req,
                    host
                        ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                        : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    return vkBindBufferMemory(device, buffer.handle, buffer.memory, 0);
}
VkResult Resources::makeImage(Image& image, VkExtent2D extent, VkFormat format,
                              VkImageUsageFlags usage) {
    image.device = device;
    const VkImageCreateInfo info{.sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                 .imageType   = VK_IMAGE_TYPE_2D,
                                 .format      = format,
                                 .extent      = {extent.width, extent.height, 1},
                                 .mipLevels   = 1,
                                 .arrayLayers = 1,
                                 .samples     = VK_SAMPLE_COUNT_1_BIT,
                                 .tiling      = VK_IMAGE_TILING_OPTIMAL,
                                 .usage       = usage};
    VK_TRY(vkCreateImage(device, &info, nullptr, &image.handle));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image.handle, &req);
    VK_TRY(allocate(image, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    VK_TRY(vkBindImageMemory(device, image.handle, image.memory, 0));
    VkImageAspectFlags aspect = usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                    ? VK_IMAGE_ASPECT_DEPTH_BIT
                                    : VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageViewCreateInfo view{.sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                     .image            = image.handle,
                                     .viewType         = VK_IMAGE_VIEW_TYPE_2D,
                                     .format           = format,
                                     .subresourceRange = {aspect, 0, 1, 0, 1}};
    return vkCreateImageView(device, &view, nullptr, &image.view);
}

VkResult Resources::init() {
    VK_TRY(makeBuffer(camera, sizeof(FrameUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true));
    VkDescriptorSetLayoutBinding bindings[4]{};
    for (unsigned i = 0; i < 4; ++i)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                       VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    const VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 4,
        .pBindings    = bindings};
    VK_TRY(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout));
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VK_TRY(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &frameLayout));
    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * capacity + 3}};
    const VkDescriptorPoolCreateInfo poolInfo{
        .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets       = capacity + 1,
        .poolSizeCount = 2,
        .pPoolSizes    = sizes};
    VK_TRY(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool     = pool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &frameLayout};
    VK_TRY(vkAllocateDescriptorSets(device, &alloc, &frameSet));
    VkSamplerCreateInfo sampleInfo{.sType     = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                   .magFilter = VK_FILTER_LINEAR,
                                   .minFilter = VK_FILTER_LINEAR};
    VK_TRY(vkCreateSampler(device, &sampleInfo, nullptr, &sampler));
    sampleInfo.magFilter = sampleInfo.minFilter = VK_FILTER_NEAREST;
    sampleInfo.addressModeU = sampleInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_TRY(vkCreateSampler(device, &sampleInfo, nullptr, &nearest));
    VK_TRY(makeImage(shadow, {shadowSize, shadowSize}, VK_FORMAT_D32_SFLOAT,
                     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
    const uint32_t pixel = 0xffffffff;
    VK_TRY(uploadImage(white, {1, 1}, VK_FORMAT_R8G8B8A8_UNORM, &pixel, sizeof(pixel)));
    auto sky = bake_environment();
    return uploadImage(environment, {skyWidth, skyHeight * skyBands}, hdrFormat, sky.data(),
                       sky.size() * sizeof(uint16_t));
}

static void bindImages(VkDevice device, VkDescriptorSet set, uint32_t first,
                       std::span<const VkDescriptorImageInfo> images) {
    std::array<VkWriteDescriptorSet, 4> writes{};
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

VkResult Resources::createTargets(VkExtent2D extent) {
    VK_TRY(makeImage(depth, extent, VK_FORMAT_D32_SFLOAT,
                     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
    VK_TRY(makeImage(hdr, extent, hdrFormat,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
    const VkDescriptorBufferInfo uniform{camera.handle, 0, sizeof(FrameUniforms)};
    const VkWriteDescriptorSet write{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                     .dstSet          = frameSet,
                                     .dstBinding      = 0,
                                     .descriptorCount = 1,
                                     .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                     .pBufferInfo     = &uniform};
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    const VkDescriptorImageInfo images[] = {
        {nearest, shadow.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
        {sampler, environment.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {nearest, hdr.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    bindImages(device, frameSet, 1, images);
    return VK_SUCCESS;
}
void Resources::clear() {
    if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
    if (layout) vkDestroyDescriptorSetLayout(device, layout, nullptr);
    if (frameLayout) vkDestroyDescriptorSetLayout(device, frameLayout, nullptr);
    if (sampler) vkDestroySampler(device, sampler, nullptr);
    if (nearest) vkDestroySampler(device, nearest, nullptr);
    white.reset();
    shadow.reset();
    environment.reset();
    hdr.reset();
    textures.clear();
    images.clear();
    meshes.clear();
    depth.reset();
    camera.reset();
}

// Startup uploads share the frame command buffer. Wait before reusing it or freeing staging data.
VkResult Resources::beginUpload() {
    VK_TRY(vkQueueWaitIdle(queue));
    VK_TRY(vkResetCommandBuffer(cmd, 0));
    const VkCommandBufferBeginInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    return vkBeginCommandBuffer(cmd, &info);
}
VkResult Resources::finishUpload() {
    VK_TRY(vkEndCommandBuffer(cmd));
    const VkSubmitInfo submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    VK_TRY(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    return vkQueueWaitIdle(queue);
}
VkResult Resources::upload(const assets::Geometry& geometry, bool generated, uint32_t replace) {
    auto mesh       = std::make_unique<Mesh>();
    mesh->generated = generated;
    mesh->count     = geometry.indices.size();
    for (const auto& v : geometry.vertices)
        for (const auto joint : v.joints)
            mesh->maxJoint = std::max(mesh->maxJoint, uint32_t(joint));
    const auto vb = geometry.vertices.size() * sizeof(assets::Vertex);
    const auto ib = geometry.indices.size() * sizeof(uint32_t);
    Buffer vertices, indices;
    VK_TRY(makeBuffer(vertices, vb, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true));
    VK_TRY(makeBuffer(indices, ib, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true));
    VK_TRY(vertices.write(geometry.vertices.data(), vb));
    VK_TRY(indices.write(geometry.indices.data(), ib));
    VK_TRY(makeBuffer(mesh->vertices, vb,
                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false));
    VK_TRY(makeBuffer(mesh->indices, ib,
                      VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false));
    VK_TRY(beginUpload());
    VkBufferCopy v{0, 0, vb}, i{0, 0, ib};
    vkCmdCopyBuffer(cmd, vertices.handle, mesh->vertices.handle, 1, &v);
    vkCmdCopyBuffer(cmd, indices.handle, mesh->indices.handle, 1, &i);
    const VkMemoryBarrier barrier{
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0,
                         1, &barrier, 0, nullptr, 0, nullptr);
    VK_TRY(finishUpload());
    // finishUpload waits for the queue. Keep the old buffers alive until success.
    if (replace)
        meshes[replace - 1] = std::move(mesh);
    else
        meshes.push_back(std::move(mesh));
    return VK_SUCCESS;
}

VkResult Resources::uploadImage(Image& image, VkExtent2D extent, VkFormat format, const void* bytes,
                                size_t size) {
    Buffer staging;
    VK_TRY(makeBuffer(staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true));
    VK_TRY(staging.write(bytes, size));
    VK_TRY(makeImage(image, extent, format,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
    VK_TRY(beginUpload());
    VkImageMemoryBarrier barrier{.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                 .dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
                                 .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
                                 .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .image               = image.handle,
                                 .subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);
    const VkBufferImageCopy copy{.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                 .imageExtent      = {extent.width, extent.height, 1}};
    vkCmdCopyBufferToImage(cmd, staging.handle, image.handle, barrier.newLayout, 1, &copy);
    barrier.srcAccessMask = barrier.dstAccessMask;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout     = barrier.newLayout;
    barrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    return finishUpload();
}

VkResult Resources::upload(const platform::Pixels& pixels, VkFormat format) {
    auto image = std::make_unique<Image>();
    VK_TRY(uploadImage(*image, {pixels.width, pixels.height}, format, pixels.rgba.data(),
                       pixels.rgba.size()));
    images.push_back(std::move(image));
    return VK_SUCCESS;
}

VkResult Resources::bindTexture(const ImageSlots& slots) {
    if (textures.size() >= capacity) return VK_ERROR_OUT_OF_POOL_MEMORY;
    VkDescriptorImageInfo bindings[4]{};
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto view = slots[i] ? images[slots[i] - 1]->view : white.view;
        bindings[i]     = {sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool     = pool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &layout};
    VkDescriptorSet set{};
    VK_TRY(vkAllocateDescriptorSets(device, &alloc, &set));
    bindImages(device, set, 0, bindings);
    textures.push_back({set, slots[1] != 0});
    return VK_SUCCESS;
}

VkResult Resources::discardAfter(engine::profile::ResidentAssets keep) {
    if (keep.texture_sets < textures.size()) {
        std::array<VkDescriptorSet, capacity> sets;
        uint32_t count = 0;
        for (size_t i = keep.texture_sets; i < textures.size(); ++i)
            sets[count++] = textures[i].set;
        VK_TRY(vkFreeDescriptorSets(device, pool, count, sets.data()));
        textures.resize(keep.texture_sets);
    }
    images.resize(keep.images);
    meshes.resize(keep.meshes);
    return VK_SUCCESS;
}

// Column-major projection * view. Vulkan depth is [0,1], screen Y points down.
VkResult Resources::updateCamera(const engine::Camera& eye, float aspect, engine::PointLight light,
                                 const engine::Lighting& lighting) {
    const FrameUniforms frame{engine::view_projection(eye.position, eye.yaw, eye.pitch, aspect),
                              {eye.position.x, eye.position.y, eye.position.z, 1},
                              {light.position.x, light.position.y, light.position.z, 1},
                              {light.intensity.x, light.intensity.y, light.intensity.z, 0},
                              {lighting.sun_direction.x, lighting.sun_direction.y,
                               lighting.sun_direction.z, lighting.environment},
                              {lighting.sun_radiance.x, lighting.sun_radiance.y,
                               lighting.sun_radiance.z, lighting.exposure},
                              {lighting.shadows ? 1.f : 0.f, lighting.shadow_extent,
                               lighting.shadow_extent * (48.f / 13.f),
                               lighting.shadow_passes() > 1 ? shadowSize * .5f : 0.f},
                              lighting.parameters};
    return camera.write(&frame, sizeof(frame));
}
void Resources::draw(VkPipelineLayout pipelineLayout, const engine::Draw& item, Batch batch) {
    const auto& mesh    = *meshes[item.mesh.id - 1];
    const auto& mat     = item.material;
    const auto& texture = textures[mat.texture.id - 1];
    const Object object{item.matrix(),
                        {mat.tint.x, mat.tint.y, mat.tint.z, mat.emission},
                        {mat.tiling, mat.metallic, mat.roughness, mat.occlusion_strength},
                        {texture.hasNormal ? mat.normal_scale : 0.f, mat.parameters.x,
                         mat.parameters.y, mat.parameters.z},
                        {batch.enabled, batch.base, batch.joints, batch.cascade}};
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &mesh.vertices.handle, &offset);
    vkCmdBindIndexBuffer(cmd, mesh.indices.handle, 0, VK_INDEX_TYPE_UINT32);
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
