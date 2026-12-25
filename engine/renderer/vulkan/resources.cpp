#include "vulkan/resources.h"

#include <array>
#include <cmath>
#include <cstring>

namespace gpu {
struct FrameUniforms {
    float viewProjection[16];
    float eye[4], lightPosition[4], intensity[4];
};

#define VK_TRY(call)                             \
    do {                                         \
        const auto status = (call);              \
        if (status != VK_SUCCESS) return status; \
    } while (false)

Buffer::~Buffer() {
    reset();
}
void Buffer::reset() {
    if (handle) vkDestroyBuffer(device, handle, nullptr);
    if (memory) vkFreeMemory(device, memory, nullptr);
    memory = {};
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
    if (memory) vkFreeMemory(device, memory, nullptr);
    view   = {};
    handle = {};
    memory = {};
}

VkResult Resources::allocate(VkDeviceMemory& memory, VkMemoryRequirements req,
                             VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & flags) == flags) {
            const VkMemoryAllocateInfo info{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                            .allocationSize  = req.size,
                                            .memoryTypeIndex = i};
            return vkAllocateMemory(device, &info, nullptr, &memory);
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
    VK_TRY(allocate(buffer.memory, req,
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
    VK_TRY(allocate(image.memory, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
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
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    const VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings    = bindings};
    VK_TRY(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout));
    constexpr uint32_t capacity        = 128;
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, capacity},
                                          {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, capacity}};
    const VkDescriptorPoolCreateInfo poolInfo{
        .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets       = capacity,
        .poolSizeCount = 2,
        .pPoolSizes    = sizes};
    VK_TRY(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
    const VkSamplerCreateInfo sampleInfo{.sType     = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                         .magFilter = VK_FILTER_LINEAR,
                                         .minFilter = VK_FILTER_LINEAR};
    return vkCreateSampler(device, &sampleInfo, nullptr, &sampler);
}
void Resources::clear() {
    if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
    if (layout) vkDestroyDescriptorSetLayout(device, layout, nullptr);
    if (sampler) vkDestroySampler(device, sampler, nullptr);
    textures.clear();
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
VkResult Resources::upload(const assets::Geometry& geometry) {
    auto mesh     = std::make_unique<Mesh>();
    mesh->count   = geometry.indices.size();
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
    meshes.push_back(std::move(mesh));
    return VK_SUCCESS;
}

VkResult Resources::upload(const platform::Pixels& pixels) {
    auto texture = std::make_unique<Texture>();
    Buffer staging;
    VK_TRY(makeBuffer(staging, pixels.rgba.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true));
    VK_TRY(staging.write(pixels.rgba.data(), pixels.rgba.size()));
    VK_TRY(makeImage(texture->image, {pixels.width, pixels.height}, VK_FORMAT_R8G8B8A8_SRGB,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
    VK_TRY(beginUpload());
    VkImageMemoryBarrier barrier{.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                 .dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
                                 .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
                                 .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .image               = texture->image.handle,
                                 .subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);
    const VkBufferImageCopy copy{.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                 .imageExtent      = {pixels.width, pixels.height, 1}};
    vkCmdCopyBufferToImage(cmd, staging.handle, texture->image.handle, barrier.newLayout, 1, &copy);
    barrier.srcAccessMask = barrier.dstAccessMask;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout     = barrier.newLayout;
    barrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    VK_TRY(finishUpload());
    const VkDescriptorSetAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .descriptorPool     = pool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &layout};
    VK_TRY(vkAllocateDescriptorSets(device, &alloc, &texture->set));
    const VkDescriptorBufferInfo uniform{camera.handle, 0, sizeof(FrameUniforms)};
    const VkDescriptorImageInfo image{sampler, texture->image.view, barrier.newLayout};
    const VkWriteDescriptorSet writes[] = {
        {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet          = texture->set,
         .dstBinding      = 0,
         .descriptorCount = 1,
         .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
         .pBufferInfo     = &uniform},
        {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet          = texture->set,
         .dstBinding      = 1,
         .descriptorCount = 1,
         .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
         .pImageInfo      = &image}};
    vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
    textures.push_back(std::move(texture));
    return VK_SUCCESS;
}

// Column-major projection * view. Vulkan depth is [0,1], screen Y points down.
VkResult Resources::updateCamera(const engine::Camera& eye, float aspect,
                                 engine::PointLight light) {
    const float s = std::sin(eye.yaw), c = std::cos(eye.yaw), p = std::sin(eye.pitch),
                q = std::cos(eye.pitch);
    const engine::Vec3 right{c, 0, s}, up{-s * p, q, c * p}, forward{s * q, p, -c * q};
    const auto offset = [&](engine::Vec3 axis) {
        return -(axis.x * eye.position.x + axis.y * eye.position.y + axis.z * eye.position.z);
    };
    constexpr float nearZ = .05f, farZ = 120.f, z = farZ / (farZ - nearZ);
    const float fy = 1.55f, fx = fy / aspect;
    const FrameUniforms frame{
        {fx * right.x, -fy * up.x, z * forward.x, forward.x, fx * right.y, -fy * up.y,
         z * forward.y, forward.y, fx * right.z, -fy * up.z, z * forward.z, forward.z,
         fx * offset(right), -fy * offset(up), z * (offset(forward) - nearZ), offset(forward)},
        {eye.position.x, eye.position.y, eye.position.z, 1},
        {light.position.x, light.position.y, light.position.z, 1},
        {light.intensity.x, light.intensity.y, light.intensity.z, 0}};
    return camera.write(&frame, sizeof(frame));
}
void Resources::draw(VkPipelineLayout pipelineLayout, const engine::Draw& item) {
    const auto& mesh    = *meshes[item.mesh.id - 1];
    const auto& mat     = item.material;
    const auto& texture = *textures[mat.texture.id - 1];
    const auto t = item.position, k = item.scale;
    const float c = std::cos(item.yaw), s = std::sin(item.yaw);
    const Object object{
        {k.x * c, 0, -k.x * s, 0, 0, k.y, 0, 0, k.z * s, 0, k.z * c, 0, t.x, t.y, t.z, 1},
        {mat.tint.x, mat.tint.y, mat.tint.z, mat.emission},
        {mat.tiling, mat.tiling, 0, 0}};
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &mesh.vertices.handle, &offset);
    vkCmdBindIndexBuffer(cmd, mesh.indices.handle, 0, VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1,
                            &texture.set, 0, nullptr);
    vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(object), &object);
    vkCmdDrawIndexed(cmd, mesh.count, 1, 0, 0, 0);
}
}  // namespace gpu
