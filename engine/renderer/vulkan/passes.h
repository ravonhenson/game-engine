#pragma once
#include <functional>

#include "vulkan/frame_graph.h"
#include "vulkan/pipelines.h"
#include "vulkan/profiler.h"
#include "vulkan/swapchain.h"

namespace gpu {

// References are borrowed for a single command recording.
struct Passes {
    VkCommandBuffer commandBuffer;
    const Swapchain& target;
    const Pipelines& pipelines;
    Resources& resources;
    const FrameResources& frame;
    const Instancing& instances;
    GeometryFrame& geometry;
    const ClusterPipelines& clusterPipelines;
    const ClusterFrame& clusters;
    FrameProfiler& profiler;
    const engine::Lighting& lighting;
    const engine::Camera& camera;
    bool scene;
    const std::function<void(VkCommandBuffer)>& overlay;
    const LocalShadows& local;
    const RayFrame* rays{};
    uint32_t drawCount = 0;

    void record(const FrameGraph& graph, uint32_t imageIndex, std::span<const engine::Draw> draws,
                VkBuffer readback, VkBuffer linear, VkBuffer diagnostics);

private:
    void viewport(VkExtent2D size, float minDepth = 0);
    void drawMotion(std::span<const engine::Draw> draws, bool blend);
    void drawDepth(std::span<const engine::Draw> draws);
    void drawShadow(std::span<const engine::Draw> draws, bool punctual = false);
    void fullscreen(uint32_t index, FrameGraph::Operation operation);
    void drawScene(uint32_t imageIndex, std::span<const engine::Draw> draws);
};

}  // namespace gpu
