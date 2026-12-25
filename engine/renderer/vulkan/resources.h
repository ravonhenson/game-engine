#pragma once
#include <vulkan/vulkan.h>

#include <memory>
#include <vector>

#include "assets/mesh.h"
#include "engine/engine.h"
#include "platform/platform.h"

namespace gpu {
struct Buffer {
    VkDevice device{};
    VkBuffer handle{};
    VkDeviceMemory memory{};
    Buffer()                         = default;
    Buffer(const Buffer&)            = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer();
    void reset();
    VkResult write(const void* data, VkDeviceSize size);
};
struct Image {
    VkDevice device{};
    VkImage handle{};
    VkImageView view{};
    VkDeviceMemory memory{};
    Image()                        = default;
    Image(const Image&)            = delete;
    Image& operator=(const Image&) = delete;
    ~Image();
    void reset();
};
struct Mesh {
    Buffer vertices, indices;
    uint32_t count{};
};
struct Texture {
    Image image;
    VkDescriptorSet set{};
};
struct Object {
    float model[16];
    float tint[4];
    float uvScale[4];
};
struct Resources {
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    VkCommandBuffer cmd{};
    Buffer camera;
    Image depth;
    VkSampler sampler{};
    VkDescriptorSetLayout layout{};
    VkDescriptorPool pool{};
    std::vector<std::unique_ptr<Mesh>> meshes;
    std::vector<std::unique_ptr<Texture>> textures;

    VkResult init();
    void clear();
    VkResult makeImage(Image& image, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage);
    VkResult upload(const assets::Geometry& geometry);
    VkResult upload(const platform::Pixels& pixels);
    VkResult updateCamera(const engine::Camera& camera, float aspect, engine::PointLight light);
    void draw(VkPipelineLayout pipelineLayout, const engine::Draw& object);

private:
    VkResult allocate(VkDeviceMemory& memory, VkMemoryRequirements requirements,
                      VkMemoryPropertyFlags flags);
    VkResult makeBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, bool host);
    VkResult beginUpload();
    VkResult finishUpload();
};
}  // namespace gpu
