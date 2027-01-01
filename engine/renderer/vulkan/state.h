#pragma once
#include <array>
#include <functional>
#include <utility>

#include "vulkan/asset_cache.h"
#include "vulkan/frame_graph.h"
#include "vulkan/pipelines.h"
#include "vulkan/profiler.h"
#include "vulkan/ray_queries.h"
#include "vulkan/swapchain.h"
#include "vulkan/temporal.h"

struct VulkanState {
    explicit VulkanState(assets::Catalog catalog = {}) : assets(resources, std::move(catalog)) {}
    gpu::Context context;
    gpu::Swapchain target;
    gpu::Pipelines pipelines;
    engine::profile::RendererStats stats;
    gpu::FrameProfiler profiler{stats};
    gpu::Resources resources;
    gpu::FrameGraph graph;
    gpu::MotionHistory motion;
    gpu::LocalShadows localShadows;
    gpu::Instancing::Pipeline culling;
    gpu::ClusterPipelines clusterPipelines;
    gpu::GeometryPipelines geometryPipelines;
    gpu::RayPipeline rayPipeline;
    gpu::ProbeHistory probeHistory;
    gpu::ProbeScratch probeScratch;
    struct FrameSlot {
        gpu::FrameCommands commands;
        gpu::FrameResources data;
        gpu::Instancing instances;
        gpu::ClusterFrame clusters;
        gpu::GeometryFrame geometry;
        std::unique_ptr<gpu::RayFrame> rays;
    };
    std::array<FrameSlot, gpu::maxFramesInFlight> frames;
    gpu::AssetCache assets;
    std::function<void(VkCommandBuffer)> overlay;

    ~VulkanState();
    VkResult init(platform::Window* window, bool scene, const assets::Panorama* panorama = nullptr,
                  bool validation = true, uint32_t frameCount = 2, bool indexedTextures = true,
                  bool probeRays = false);
    VkResult drainProfiles(std::vector<engine::profile::Frame>& completed);
    bool releaseAssets();
    VkResult drawFrame(const engine::Camera& camera = {}, std::span<const engine::Draw> draws = {},
                       engine::PointLight light = {}, const engine::Lighting& lighting = {},
                       const char* capture = nullptr, const engine::InstanceScene& population = {},
                       engine::HdrImage* hdr = nullptr, engine::TemporalImage* temporal = nullptr);

private:
    bool scene_        = false;
    VkResult terminal_ = VK_SUCCESS;
    uint32_t nextSlot() const {
        return static_cast<uint32_t>(stats.submitted % stats.frames_in_flight);
    }
    VkResult rebuild();
    VkResult render(const engine::Camera&, std::span<const engine::Draw>, engine::PointLight,
                    const engine::Lighting&, const char*, const engine::InstanceScene&,
                    engine::HdrImage*, engine::TemporalImage*);
};
