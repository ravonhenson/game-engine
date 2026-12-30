#pragma once
#include <vulkan/vulkan.h>

#include <array>
#include <deque>
#include <memory>
#include <vector>

#include "assets/mesh.h"
#include "assets/panorama.h"
#include "engine/camera.h"
#include "engine/profile.h"
#include "engine/scene.h"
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
    VkDeviceSize capacity{};  // Logical buffer size, excluding allocation padding.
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
    VkExtent2D extent{};
    uint64_t payload{}, rgba{};
    uint32_t levels{};
    assets::Encoding encoding{};
    std::shared_ptr<const assets::TextureData> pending;
    std::vector<assets::Mip> mips;
    Image()                        = default;
    Image(const Image&)            = delete;
    Image& operator=(const Image&) = delete;
    ~Image();
    void reset();
};
struct Mesh {
    engine::GeometryId geometry_id{};
    Buffer vertices;
    VkDeviceSize indexOffset{};
    std::vector<std::byte> pending;
    bool generated = false;
    uint32_t count{}, vertexCount{}, maxJoint{};
    uint64_t revision{};
    engine::Vec3 center{}, extent{};
};
constexpr VkFormat confidenceFormat = VK_FORMAT_R8_UNORM;
constexpr VkFormat metadataFormat   = VK_FORMAT_R32G32_UINT;
constexpr VkFormat hdrFormat        = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr uint32_t shadowSize       = 2048;
struct Texture {
    VkDescriptorSet set{};
    bool hasNormal{}, normalXY{};
};
using ImageSlots =
    std::array<uint32_t, assets::map_count>;  // Zero selects the built-in white image.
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
    uint32_t selector   = 0;  // Shadow split, material ID or instanced model/LOD index.
    bool defaultSurface = false;
};
// Views into the graph pool remain valid until resize or a scene boundary.
struct FrameTargets {
    const Image *prepass{}, *depth{}, *hdr{}, *resolved{}, *shadow{}, *previous{};
    const Image *motion{}, *tags{}, *previousColor{}, *previousMetadata{}, *filtered{}, *metadata{};
    const Image* confidence{};
    bool operator==(const FrameTargets&) const = default;
};
struct ClusterUniforms {
    uint32_t grid[4]{}, storage[4]{};
    float depth[4]{};
};
struct TemporalUniforms {
    // Shared with shaders/frame.glsl.
    enum Flag : uint32_t {
        hasHistory        = 1u,
        antialiasing      = 2u,
        reactiveSky       = 4u,
        resolveConfidence = 8u,
        transparentLayers = 16u,
    };
    bool has(Flag bit) const { return (frame[3] & bit) != 0; }
    void set(Flag bit) { frame[3] |= bit; }
    engine::Mat4 previousViewProjection{};
    float jitter[4]{};    // jitter in render pixels, render width/height
    uint32_t frame[4]{};  // output width/height, debug view, flags
};
using MotionWord = std::array<uint32_t, 4>;
// Everything writable by the host or renderer for a specific frame slot.
struct FrameResources {
    Buffer camera, staging;
    VkDeviceSize stagingCapacity{};
    bool transientStaging{};
    FrameTargets targets;
    VkDescriptorSet frameSet{}, confidenceSet{};
    void resetStaging() {
        staging.reset();
        stagingCapacity  = 0;
        transientStaging = false;
    }
};
struct Resources {
    engine::profile::Allocations allocations;
    engine::profile::TextureMemory textureMemory;
    uint64_t rejectedBytes{};
    bool bcSupported{};
    uint32_t maxStorageBytes{}, maxLights{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    bool uploadsPending{};
    engine::profile::Uploads uploads;
    VkResult recordUploads(VkCommandBuffer cmd, FrameResources& frame);
    void submitted(uint64_t submission);
    Image environment, white;
    VkSampler nearest{};
    VkDescriptorSetLayout frameLayout{};
    VkResult initFrame(FrameResources& frame);
    void bindFrame(FrameResources& frame, FrameTargets targets);
    VkSampler sampler{};
    VkDescriptorSetLayout layout{};
    VkDescriptorPool framePool{};
    VkResult makeReadback(Buffer& target, VkDeviceSize bytes) {
        return makeBuffer(target, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    }
    VkResult init(VkCommandBuffer upload, uint32_t frameCount, const assets::Panorama* panorama);
    void clear();
    VkResult makeImage(Image& image, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                       uint32_t levels = 1, bool imported = false);
    // Meshes include the vacant places of released ones, by their position from one.
    std::vector<uint32_t> vacant;
    // A handle can be reused immediately. Keep the old storage through its last possible draw.
    void releaseMesh(uint32_t id) {
        retire(meshes[id - 1]);
        vacant.push_back(id);
    }
    void freeRetired(uint64_t completed);
    bool holds(uint32_t id) const { return id && id <= meshes.size() && meshes[id - 1]; }
    engine::Mesh handle(uint32_t id, uint32_t generation) const {
        return {id, generation, meshes[id - 1]->geometry_id};
    }
    engine::profile::ResidentAssets resident() const {
        return {meshes.size(), images.size(), textures.size()};
    }
    // Only discard assets that have never been submitted or whose draws have completed.
    VkResult discardAfter(engine::profile::ResidentAssets keep);
    VkResult upload(const assets::Geometry& geometry, bool generated = false, uint32_t replace = 0);
    VkResult upload(const std::shared_ptr<const assets::TextureData>& pixels);
    VkResult bindTexture(const ImageSlots& slots);
    VkResult updateCamera(Buffer& camera, const engine::Camera& eye, float aspect,
                          engine::PointLight light, const engine::Lighting& lighting,
                          bool historyValid, const ClusterUniforms& clusters,
                          const TemporalUniforms& temporal);
    const Mesh& mesh(engine::Mesh handle) const { return *meshes[handle.id - 1]; }
    VkResult makeStream(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags extra) {
        return makeBuffer(buffer, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extra, true);
    }
    VkResult makeStorage(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags extra = 0) {
        return makeBuffer(buffer, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extra, false);
    }
    void draw(VkCommandBuffer cmd, VkPipelineLayout pipelineLayout, const engine::Draw& object,
              Batch batch = {});

private:
    static constexpr uint32_t pageSize = 128;
    std::vector<VkDescriptorPool> texturePools;
    std::vector<std::unique_ptr<Mesh>> meshes;
    struct RetiredMesh {
        uint64_t after;
        std::unique_ptr<Mesh> mesh;
    };
    uint64_t lastSubmission{};
    std::deque<RetiredMesh> retired;
    void retire(std::unique_ptr<Mesh>& mesh);
    std::vector<std::unique_ptr<Image>> images;
    std::vector<Texture> textures;

    VkResult allocate(Allocation& allocation, VkMemoryRequirements requirements,
                      VkMemoryPropertyFlags flags);
    VkResult makeBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, bool host);
    VkResult stageImage(VkCommandBuffer cmd, Buffer& source, Image& image, VkExtent2D extent,
                        VkFormat format, const void* bytes, size_t size);
};
}  // namespace gpu
