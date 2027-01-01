#pragma once
#include <vulkan/vulkan.h>

#include <array>
#include <deque>
#include <list>
#include <memory>
#include <vector>

#include "assets/mesh.h"
#include "assets/panorama.h"
#include "engine/camera.h"
#include "engine/profile.h"
#include "engine/scene.h"
#include "platform/platform.h"

namespace gpu {
class RayFrame;
class LocalShadows;
struct LocalShadowUniforms;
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
    VkDeviceAddress address() const;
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
// Pages share a single vertex/index binding. A mesh owns a range until
// its last possible user has passed the submission timeline.
struct MeshPage {
    struct Range {
        VkDeviceSize start, size;
        bool free;
    };
    Buffer buffer;
    VkDeviceAddress rayAddress{};  // Stable for every suballocation in this page.
    engine::profile::MeshMemory* memory{};
    ~MeshPage();
    std::list<Range> ranges;
    using Iterator = std::list<Range>::iterator;
    Iterator claim(VkDeviceSize bytes);
    void release(Iterator range);
};
struct Acceleration;
struct JointBound {
    engine::Vec3 center, extent;
    uint32_t joint;
    float share;  // Fraction of bind-pose surface area influenced by this joint.
};
using JointBounds = std::vector<JointBound>;
struct Mesh {
    std::shared_ptr<const JointBounds> jointBounds;
    // The cached bottom level dies with this revision, after outstanding submits.
    mutable std::shared_ptr<Acceleration> acceleration;
    engine::GeometryId geometry_id{};
    std::shared_ptr<MeshPage> page;
    MeshPage::Iterator range;
    VkDeviceSize indexOffset{};
    uint32_t firstIndex() const { return uint32_t(indexOffset / sizeof(uint32_t)); }
    int32_t baseVertex() const { return int32_t(range->start / sizeof(assets::Vertex)); }
    Mesh() = default;
    ~Mesh() {
        if (page) page->release(range);
    }
    Mesh(const Mesh&)            = delete;
    Mesh& operator=(const Mesh&) = delete;
    std::vector<std::byte> pending;
    bool generated = false;
    uint32_t count{}, vertexCount{}, maxJoint{};
    uint64_t revision{};
    engine::Vec3 center{}, extent{};
    float radiusSquared{};  // About the mesh origin, including all vertices.
};
constexpr VkFormat confidenceFormat = VK_FORMAT_R8_UNORM;
constexpr VkFormat metadataFormat   = VK_FORMAT_R32G32_UINT;
constexpr VkFormat hdrFormat        = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr uint32_t shadowSize       = 2048;
using ImageSlots =
    std::array<uint32_t, assets::map_count>;  // Zero selects the built-in white image.
struct Texture {
    VkDescriptorSet set{};
    bool hasNormal{}, normalXY{};
    ImageSlots maps;
};
// Keep the page size and map order in sync with texture_table.glsl.
constexpr uint32_t texturePageWidth       = 256;
constexpr uint32_t texturePageDescriptors = texturePageWidth * assets::map_count;
static_assert(texturePageDescriptors == 1280);
struct TexturePage {
    TexturePage()                              = default;
    TexturePage(const TexturePage&)            = delete;
    TexturePage& operator=(const TexturePage&) = delete;
    VkDevice device{};
    VkDescriptorPool pool{};
    VkDescriptorSet set{};
    ~TexturePage() {
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
    }
};
using TexturePages = std::vector<std::shared_ptr<TexturePage>>;
struct MaterialData {
    std::array<float, 4> tint, parameters, maps;
    uint32_t flags, material, texture, effect;
    bool operator==(const MaterialData&) const = default;
};
struct Object {
    engine::Mat4 model;
    std::array<float, 4> tint, parameters, maps;
    uint32_t batch[4];
};
struct Batch {
    uint32_t count = 1, base = 0, joints = 0;
    bool enabled = false, individual = false;
    VkBuffer indirect{};
    VkDeviceSize offset     = 0;
    uint32_t selector       = 0;  // Shadow split, material ID or instanced model/LOD index.
    bool emissiveParameters = false;
};
// Views into the graph pool remain valid until resize or a scene boundary.
struct FrameTargets {
    const Image *prepass{}, *depth{}, *hdr{}, *resolved{}, *shadow{}, *previous{};
    const Image *motion{}, *tags{}, *previousColor{}, *previousMetadata{}, *filtered{}, *metadata{};
    const Image *confidence{}, *localAtlas{};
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
        rigidScene        = 32u,
        fixedEye          = 64u,
        fixedView         = 128u,
        steadyShading     = 256u,
        changedShading    = 512u,
        smallDepthChange  = 1024u,
    };
    bool has(Flag bit) const { return (frame[3] & bit) != 0; }
    void set(Flag bit) { frame[3] |= bit; }
    engine::Frustum visibility(const engine::Camera& camera, float aspect, bool temporal) const;
    engine::Mat4 projection(const engine::Camera& camera, float aspect) const;
    engine::Mat4 previousViewProjection{};
    float jitter[4]{};  // jitter in render pixels, render width/height
    // Output size, debug view, flags + stationary age or reference count in high 16 bits.
    uint32_t frame[4]{};
};
using MotionWord = std::array<uint32_t, 4>;
struct ProbeUpload {
    std::shared_ptr<const engine::ProbeVolume> source;
    Buffer buffer;
    bool pending = true;  // Only CPU snapshots need a staging transfer.
};

// Everything writable by the host or renderer for a specific frame slot.
struct FrameResources {
    Buffer camera, staging;
    std::shared_ptr<Image> localAtlas;  // Retain the image through this slot's last reader.
    std::shared_ptr<ProbeUpload> probes;
    bool probeDescriptor{};
    // Graph profiling owns a tiny readback until this slot's completed
    // submission is collected, including across asset releases.
    Buffer probeCounts;
    bool hasProbeCounts{};
    VkResult collectProbeCounts(engine::profile::Frame&) const;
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
    engine::profile::MeshMemory meshMemory;
    engine::profile::TextureMemory textureMemory;
    uint64_t rejectedBytes{};
    bool bcSupported{}, rayQueries{}, analyticSky{};
    uint32_t maxStorageBytes{}, maxLights{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    bool uploadsPending{};
    engine::profile::Uploads uploads;
    VkResult recordUploads(VkCommandBuffer cmd, FrameResources& frame);
    void submitted(uint64_t submission, const FrameResources& frame);
    VkResult bindProbes(FrameResources& frame,
                        const std::shared_ptr<const engine::ProbeVolume>& volume,
                        const std::shared_ptr<ProbeUpload>& live = {});
    Image environment, white;
    VkSampler nearest{};
    VkDescriptorSetLayout frameLayout{};
    VkResult initFrame(FrameResources& frame);
    void bindFrame(FrameResources& frame, FrameTargets targets);
    VkSampler sampler{};
    VkDescriptorSetLayout layout{}, indexedLayout{};
    VkDescriptorPool framePool{};
    VkResult makeReadback(Buffer& target, VkDeviceSize bytes) {
        return makeBuffer(target, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    }
    VkResult init(VkCommandBuffer upload, uint32_t frameCount, const assets::Panorama* panorama,
                  bool indexedTextures = false);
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
    VkResult texturePages(TexturePages& frame);
    VkResult updateCamera(Buffer& camera, const engine::Camera& eye, float aspect,
                          engine::PointLight light, const engine::Lighting& lighting,
                          bool historyValid, const ClusterUniforms& clusters,
                          const TemporalUniforms& temporal, const RayFrame* live,
                          const LocalShadowUniforms& local);
    const Mesh& mesh(engine::Mesh handle) const { return *meshes[handle.id - 1]; }
    VkResult makeStream(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags extra) {
        return makeBuffer(buffer, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extra, true);
    }
    VkResult makeStorage(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags extra = 0) {
        return makeBuffer(buffer, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extra, false);
    }
    MaterialData material(const engine::Material& mat, uint32_t effect, bool instanced,
                          bool emissiveParameters) const;
    bool normalXY(uint32_t id) const { return textures[id - 1].normalXY; }
    VkImageView materialMap(uint32_t id, uint32_t slot) const {
        const auto image = textures[id - 1].maps[slot];
        return image ? images[image - 1]->view : white.view;
    }
    VkDescriptorSet texture(uint32_t id) const { return textures[id - 1].set; }
    void draw(VkCommandBuffer cmd, VkPipelineLayout pipelineLayout, const engine::Draw& object,
              Batch batch = {});

private:
    std::weak_ptr<ProbeUpload> latestProbes;
    static constexpr uint32_t pageSize = 128;
    std::vector<VkDescriptorPool> texturePools;
    VkResult place(Mesh& mesh, VkDeviceSize bytes);
    std::array<std::vector<std::weak_ptr<MeshPage>>, 2> pages;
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
    TexturePages indexedPages;

    VkResult allocate(Allocation& allocation, VkMemoryRequirements requirements,
                      VkMemoryPropertyFlags flags, bool addressable = false);
    VkResult makeBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage, bool host);
    VkResult stageImage(VkCommandBuffer cmd, Buffer& source, Image& image, VkExtent2D extent,
                        VkFormat format, const void* bytes, size_t size);
};
}  // namespace gpu
