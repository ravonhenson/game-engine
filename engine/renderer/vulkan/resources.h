#pragma once
#include <vulkan/vulkan.h>

#include <memory>
#include <vector>

#include "assets/mesh.h"
#include "engine/engine.h"
#include "platform/platform.h"

namespace gpu {
struct Allocation {
    VkDeviceMemory memory{};
    engine::profile::Allocations* counters{};
    VkDeviceSize size{};
    void release(VkDevice device);
};
struct Buffer : Allocation {
    VkDevice device{};
    VkBuffer handle{};
    Buffer()                         = default;
    Buffer(const Buffer&)            = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer();
    void reset();
    VkResult write(const void* data, VkDeviceSize size);
};
struct Image : Allocation {
    VkDevice device{};
    VkImage handle{};
    VkImageView view{};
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
    engine::Mat4 model;
    float tint[4];
    float uvScale[4];
};
struct Resources {
    engine::profile::Allocations allocations;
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
    VkResult allocate(Allocation& allocation, VkMemoryRequirements requirements,
                      VkMemoryPropertyFlags flags);
    VkResult makeBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, bool host);
    VkResult beginUpload();
    VkResult finishUpload();
};
}  // namespace gpu
