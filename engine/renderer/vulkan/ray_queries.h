#pragma once

#include <memory>
#include <span>

#include "engine/probe_rays.h"
#include "vulkan/resources.h"

namespace gpu {

// Only created on the optional ray-query device. No ray tracing pipeline or
// shader binding table is needed. The query lives in a regular compute shader.
struct RayPipeline {
    VkDevice device{};
    VkDescriptorSetLayout setLayout{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{}, skin{}, light{}, blend{};
    uint32_t textureLimit{}, instanceLimit{}, primitiveLimit{}, scratchAlignment{};
    PFN_vkCreateAccelerationStructureKHR create{};
    PFN_vkDestroyAccelerationStructureKHR destroy{};
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes{};
    PFN_vkGetAccelerationStructureDeviceAddressKHR address{};
    PFN_vkCmdBuildAccelerationStructuresKHR build{};
    RayPipeline()                              = default;
    RayPipeline(const RayPipeline&)            = delete;
    RayPipeline& operator=(const RayPipeline&) = delete;
    ~RayPipeline();
    VkResult init(VkDevice logical, VkPhysicalDevice physical, VkDescriptorSetLayout frame);
};

// Multiple bottom levels can share one allocation. The handles must be
// destroyed before the last reference to the underlying buffer goes away.
struct Acceleration {
    std::shared_ptr<Buffer> storage;
    PFN_vkDestroyAccelerationStructureKHR destroy{};
    VkAccelerationStructureKHR handle{};
    VkDeviceAddress address{};
    VkDeviceSize bytes{};
    bool ready{};
    Acceleration()                               = default;
    Acceleration(const Acceleration&)            = delete;
    Acceleration& operator=(const Acceleration&) = delete;
    ~Acceleration();
};

// Submission order, independent of frame slots. Writers never overwrite the
// previous volume. Each active slot also retains any storage it still reads.
struct ProbeHistory {
    engine::ProbeRaySettings settings;
    std::shared_ptr<ProbeUpload> current, spare;
    uint64_t submission{};
    bool feedback{};
};

// Scratch resources belong to a retired frame slot. Bottom levels are
// shared across slots through the immutable mesh revision in Resources.
class RayFrame {
public:
    explicit RayFrame(const RayPipeline& pipeline) : pipeline_(pipeline) {}
    ~RayFrame();
    RayFrame(const RayFrame&)            = delete;
    RayFrame& operator=(const RayFrame&) = delete;

    VkResult prepare(Resources&, std::span<const engine::Draw>, const engine::InstanceScene&,
                     const engine::ProbeRayRequest&, const ProbeHistory&);
    void recordSkin(VkCommandBuffer, const Buffer& palette) const;
    void recordBuild(VkCommandBuffer) const;
    void trace(VkCommandBuffer) const;
    void illuminate(VkCommandBuffer, VkDescriptorSet frame, const Buffer& palette) const;
    void blend(VkCommandBuffer) const;
    void copy(VkCommandBuffer) const;
    void copyUpdate(VkCommandBuffer) const;
    VkResult readUpdate(engine::ProbeUpdateCapture&) const;
    void publish(ProbeHistory&, uint64_t submission) const;
    void releaseUpdate();
    void submitted();
    VkResult read(engine::ProbeRayCapture&) const;
    const Buffer& topBuffer() const { return *top_->storage; }
    Buffer placements, objects, hits, readback, positions;
    Buffer materials, radiance, updateReadback;
    std::shared_ptr<ProbeUpload> previous, volume;
    engine::profile::ProbeRayStats stats;

private:
    struct RayObject {
        VkDeviceAddress vertices, indices;
        uint32_t object, material, texture, flags;
        float tiling, factor, cutoff;
        uint32_t vertexBase;
        bool operator==(const RayObject&) const = default;
    };
    static_assert(sizeof(RayObject) == 48 && offsetof(RayObject, object) == 16 &&
                  offsetof(RayObject, tiling) == 32);
    struct HitMaterial {
        engine::Mat4 model;
        engine::Vec3 tint;
        float emission;
        engine::Vec3 glow;
        float metallic, roughness, normalScale;
        uint32_t normalMap, metalRough, emissiveMap, jointBase;
        uint32_t padding[2]{};
        bool operator==(const HitMaterial&) const = default;
    };
    static_assert(sizeof(HitMaterial) == 128 && offsetof(HitMaterial, tint) == 64 &&
                  offsetof(HitMaterial, normalMap) == 104 &&
                  offsetof(HitMaterial, jointBase) == 116);
    struct Source {
        const Mesh* mesh;
        uint32_t pose, vertexBase;
        std::shared_ptr<Acceleration>* cache;
        bool animated() const { return pose != UINT32_MAX; }
    };
    struct PosedMesh {
        engine::GeometryId id;
        uint64_t revision{};
        uint32_t vertexBase{};
        std::shared_ptr<Acceleration> target;
        std::vector<engine::Mat4> matrices;
    };
    struct SkinJob {
        VkDeviceAddress vertices, palette, positions;
        uint32_t count;
        uint32_t padding{};
    };
    struct Build {
        bool animated{};
        VkAccelerationStructureGeometryKHR geometry{};
        VkAccelerationStructureBuildRangeInfoKHR range{};
        VkDeviceSize scratch{}, size{};
        std::shared_ptr<Acceleration> target;
        VkAccelerationStructureBuildGeometryInfoKHR info() const;
        void measure(const RayPipeline&);
    };
    struct Parameters {
        engine::Vec3 origin;
        float spacing;
        std::array<uint32_t, 3> counts;
        uint32_t seed, pass;
        float maxDistance;
        uint32_t mask, storeDirections;
        VkDeviceAddress directions, positions, materials, palette, observations, previous, volume;
        float historyWeight;
        uint32_t analyticSky;
    };
    VkDeviceSize captureBytes() const {
        return stats.hit_bytes + VkDeviceSize(stats.probes) *
                                     engine::ProbeRaySettings::rays_per_probe *
                                     sizeof(engine::Vec3);
    }
    engine::ProbeRaySettings settings_{};
    std::vector<HitMaterial> lightingTable_;
    VkResult prepareUpdate(Resources&, const engine::ProbeRayRequest&, const ProbeHistory&,
                           std::vector<HitMaterial>&&);
    void dispatch(VkCommandBuffer, VkPipeline, const Parameters&, VkDescriptorSet frame = {}) const;
    const RayPipeline& pipeline_;
    Parameters parameters_{};
    VkDescriptorPool pool_{};
    VkDescriptorSet set_{};
    uint32_t textureCapacity_{};
    // Host-side mirrors live as long as this slot's buffers and descriptor set.
    bool surfacesValid_{};
    std::vector<RayObject> surfaces_;
    VkDeviceSize boundBytes_{};  // Zero invalidates cached bindings.
    std::vector<VkDescriptorImageInfo> boundTextures_;
    std::shared_ptr<Acceleration> top_;
    std::vector<std::shared_ptr<Acceleration>> bottoms_;
    std::vector<VkAccelerationStructureInstanceKHR> previous_;
    std::vector<PosedMesh> posed_;
    std::vector<SkinJob> skinJobs_;
    std::vector<Build> pending_;
    Build topBuild_;
    Buffer scratch_;
    VkDeviceSize scratchCapacity_{};
    VkResult bind(std::span<const VkDescriptorImageInfo> textures);
    VkResult prepareSkin(Resources&, std::span<Source>, const engine::InstanceScene&);
    VkResult buildBottoms(Resources&, std::span<const Source> meshes);
    VkResult prepareTop(Resources&, std::vector<VkAccelerationStructureInstanceKHR> instances);
};
}  // namespace gpu
