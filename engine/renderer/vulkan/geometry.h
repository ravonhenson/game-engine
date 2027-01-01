#pragma once
#include "vulkan/clusters.h"
#include "vulkan/local_shadows.h"
#include "vulkan/pipelines.h"
#include "vulkan/shadow_tile.h"

namespace gpu {
struct GeometryPipelines {
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline visibility{}, compact{};
    struct Sets {
        VkDescriptorSet cull{}, pack{}, graphics{};
    };
    std::array<std::array<Sets, 2>, maxFramesInFlight> slots{};
    VkResult init(VkDevice device, uint32_t count, const Instancing::Pipeline& instances);
    void clear(VkDevice device);
};

// Published only on successful submission. In-flight slots retain the old
// allocation through a resize, history reset, or a switch of rendering modes.
struct DepthHistory {
    std::shared_ptr<Buffer> buffer;
    engine::Mat4 projection{};
    VkExtent2D size{};
    engine::EffectId effect{};
    uint64_t submission{};
};

class GeometryFrame {
public:
    struct Phase {
        Buffer visibility, selected, args;
        uint32_t tasks{}, commands{};
        bool reverse{};
        VkDeviceSize bytes() const { return 4ull * (tasks + 5ull * commands); }
    };
    Phase early, late;
    Buffer table, params, readback;
    DepthHistory snapshot;
    bool enabled{}, occlusion{}, measured{}, actors{}, skinned{};
    bool predicts() const { return snapshot.buffer != nullptr; }
    bool usesHistory() const { return snapshot.submission != 0; }
    static bool requested(const engine::Lighting& lighting, std::span<const engine::Draw> draws,
                          const engine::InstanceScene& scene, bool supported);
    void reset(bool profile, size_t ordinary, size_t population);
    VkResult prepare(Resources& r, const GeometryPipelines& compute, const Pipelines& graphics,
                     uint32_t slot, const Instancing& instances, const engine::InstanceScene& scene,
                     std::span<const engine::Draw> draws, const engine::Lighting& lighting,
                     const engine::Camera& camera, float aspect, VkExtent2D size,
                     const TemporalUniforms& temporal, std::span<const MotionWord> motion,
                     const ClusterFrame& clusters, const DepthHistory& previous,
                     const LocalShadows& local);
    void cull(VkCommandBuffer cmd, bool second) const;
    void pack(VkCommandBuffer cmd, bool second) const;
    void save(VkCommandBuffer cmd, const ClusterFrame& clusters) const;
    void copyStats(VkCommandBuffer cmd) const;
    enum class Pass { shadow, depth, scene, motionDepth, motion, transparency };
    uint32_t draw(VkCommandBuffer cmd, const Pipelines& pipelines, Pass pass,
                  uint32_t split = 0) const;
    void direct(Pass pass, uint32_t indices, const Batch& batch, uint32_t split = 0);
    void setDrawCount(uint32_t count) { drawCount_ = count; }
    VkResult collect(VkDevice device, const Instancing& instances,
                     engine::profile::Frame& frame) const;
    void release();

private:
    using Word = MotionWord;
    // Camera lists reserve near and far ranges. Each light tile needs
    // one actor range because it uses the far mesh for all casters.
    static constexpr uint64_t selectionCount(uint64_t rows, uint64_t instances, uint32_t splits) {
        return rows + 2 * instances + splits * (rows + instances);
    }
    struct Params {
        engine::Mat4 clip, previous;
        std::array<engine::Plane, 6> planes;
        engine::Vec3 eye;
        float pad;
        std::array<ShadowTile::Parameters, 3> tiles;
        Word counts, offsets, dims;
        std::array<LocalShadowFace, LocalShadows::maxFaces> local;
    };
    static_assert(offsetof(Params, local) == 432 && sizeof(Params) == 1968);
    struct State {
        VkBuffer page;
        VkDescriptorSet texture;
        uint32_t effect;
        bool masked, blend, custom, indexed;
        bool operator==(const State&) const = default;
    };
    struct Description {
        State state;
        engine::Mesh mesh;
        uint64_t revision;
        MaterialData material;
        bool casts;
        bool operator==(const Description&) const = default;
    };
    std::vector<Description> cache_;
    uint32_t cachedSplits_{}, cachedMeshes_{}, cachedMaterials_{};
    engine::Vec3 cachedForward_{};
    bool cacheValid_{}, cachedMasks_{};
    struct Candidate {
        State state;
        uint32_t row, first, index;
        bool actor, farLod;
        float depth;
    };
    struct Task {
        State state;
        uint32_t first, count;
        bool actor, farLod;
    };
    struct Range {
        uint32_t first{}, end{};
    };
    std::array<Range, 4 + LocalShadows::maxFaces> views_{};
    uint32_t sunCount_{}, localCount_{};
    std::array<uint32_t, LocalShadows::maxFaces> faceIndices_{};
    TexturePages textures_;
    std::vector<Task> tasks_;
    struct PendingBatch {
        uint32_t index, triangles;
        bool camera;
    };
    std::vector<PendingBatch> pending_;
    std::vector<Candidate> opaque_, transparent_, casters_;
    std::vector<uint32_t> meshes_, materials_, counts_, groups_;
    std::vector<VkBuffer> pages_;
    std::vector<Word> words_;
    uint32_t taskBase_{}, historyBase_{}, rows_{}, joints_{}, drawCount_{};
    bool prepass_{}, reuseDepth_{};
    engine::profile::GeometryStats stats_{};
    const GeometryPipelines* pipelines_{};
    const std::array<GeometryPipelines::Sets, 2>* sets_{};

    VkResult build(Resources& r, const Pipelines& pipelines, const engine::InstanceScene& scene,
                   std::span<const engine::Draw> draws, const engine::Lighting& lighting,
                   const engine::Camera& camera, Params& view, std::span<const Word> motion);
    void bind(const Resources& r, const Instancing& instances, const ClusterFrame& clusters,
              bool second);
};
}  // namespace gpu
