#pragma once

#include "vulkan/context.h"
#include "vulkan/resources.h"

namespace gpu {

// Compute uses its own layout. The graphics layout already includes the
// culling pipeline's storage descriptors, which need no lighting visibility.
struct ClusterPipelines {
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    std::array<VkDescriptorSet, maxFramesInFlight> sets{};
    VkPipelineLayout layout{};
    VkPipeline reduce{}, assign{};
    VkResult init(VkDevice device, uint32_t slots);
    void clear(VkDevice device);
};

// All writable resources and readback counters belong to one timeline slot.
class ClusterFrame {
public:
    Buffer lights, hierarchy, lists, counts;
    ClusterUniforms uniforms{};
    bool reuseDepth{}, measured{};
    bool active() const { return uniforms.grid[2] != 0; }
    VkResult prepare(Resources& resources, VkExtent2D size, const engine::Camera& camera,
                     const engine::Lighting& lighting, bool standardCoverage, bool profile);
    void bind(const Resources& resources, const FrameResources& frame,
              const ClusterPipelines& pipelines, uint32_t slot);
    void reduce(VkCommandBuffer cmd, const ClusterPipelines& pipelines) const;
    void assign(VkCommandBuffer cmd, const ClusterPipelines& pipelines) const;
    void readCounts(VkCommandBuffer cmd) const;
    VkResult collect(VkDevice device, engine::profile::Frame& result) const;
    void release();

private:
    struct Level {
        uint32_t width, height, source, destination;
    };
    std::vector<Level> levels_;
    VkDescriptorSet computeSet_{};
    engine::profile::ClusterStats stats_{};
    uint32_t cellCount() const { return stats_.tiles_x * stats_.tiles_y * stats_.slices; }
    VkResult upload(Resources& resources, const engine::Lighting& lighting);
};

}  // namespace gpu
