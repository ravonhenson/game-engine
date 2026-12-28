#pragma once
#include <vulkan/vulkan.h>

#include <array>
#include <memory>
#include <vector>

#include "engine/camera.h"
#include "engine/profile.h"
#include "engine/scene.h"
#include "platform/platform.h"

namespace assets {
struct Geometry;
}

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
    void swap(Buffer& other) noexcept;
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
    bool generated = false;
    uint32_t count{}, maxJoint{};
};
constexpr VkFormat hdrFormat  = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr uint32_t shadowSize = 2048;
struct Texture {
    VkDescriptorSet set{};
    bool hasNormal{};
};
using ImageSlots = std::array<uint32_t, 4>;  // Zero selects the built-in white image.
struct Object {
    engine::Mat4 model;
    float tint[4];
    float parameters[4], maps[4];
    uint32_t batch[4];
};
struct Batch {
    uint32_t count = 1, base = 0, joints = 0;
    bool enabled = false, individual = false;
    VkBuffer indirect{};
    VkDeviceSize offset = 0;
    uint32_t cascade    = 0;
};
struct Resources {
    engine::profile::Allocations allocations;
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    VkCommandBuffer cmd{};
    Buffer camera;
    Image depth, hdr, shadow, environment, white;
    VkSampler nearest{};
    VkDescriptorSetLayout frameLayout{};
    VkDescriptorSet frameSet{};
    VkResult createTargets(VkExtent2D size);
    VkSampler sampler{};
    VkDescriptorSetLayout layout{};
    VkDescriptorPool pool{};
    VkResult makeReadback(Buffer& target, VkDeviceSize bytes) {
        return makeBuffer(target, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    }
    VkResult init();
    void clear();
    VkResult makeImage(Image& image, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage);
    engine::profile::ResidentAssets resident() const {
        return {meshes.size(), images.size(), textures.size()};
    }
    // Only discard assets that have never been submitted or whose draws have completed.
    VkResult discardAfter(engine::profile::ResidentAssets keep);
    VkResult upload(const assets::Geometry& geometry, bool generated = false, uint32_t replace = 0);
    VkResult upload(const platform::Pixels& pixels, VkFormat format);
    VkResult bindTexture(const ImageSlots& slots);
    VkResult updateCamera(const engine::Camera& camera, float aspect, engine::PointLight light,
                          const engine::Lighting& lighting);
    const Mesh& mesh(engine::Mesh handle) const { return *meshes[handle.id - 1]; }
    VkResult makeStream(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags extra) {
        return makeBuffer(buffer, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extra, true);
    }
    void draw(VkPipelineLayout pipelineLayout, const engine::Draw& object, Batch batch = {});

private:
    static constexpr uint32_t capacity = 128;
    std::vector<std::unique_ptr<Mesh>> meshes;
    std::vector<std::unique_ptr<Image>> images;
    std::vector<Texture> textures;

    VkResult allocate(Allocation& allocation, VkMemoryRequirements requirements,
                      VkMemoryPropertyFlags flags);
    VkResult makeBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, bool host);
    VkResult uploadImage(Image& image, VkExtent2D extent, VkFormat format, const void* bytes,
                         size_t size);
    VkResult beginUpload();
    VkResult finishUpload();
};
}  // namespace gpu
