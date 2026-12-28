#pragma once
#include <functional>
#include <utility>

#include "vulkan/asset_cache.h"
#include "vulkan/pipelines.h"
#include "vulkan/profiler.h"
#include "vulkan/swapchain.h"

struct VulkanState {
    explicit VulkanState(assets::Catalog catalog = {}) : assets(resources, std::move(catalog)) {}
    gpu::Context context;
    gpu::Swapchain target;
    gpu::Pipelines pipelines;
    gpu::FrameProfiler profiler;
    gpu::Resources resources;
    gpu::Instancing instances;
    gpu::AssetCache assets;
    std::function<void(VkCommandBuffer)> overlay;

    ~VulkanState();
    VkResult init(platform::Window* window, bool scene);
    VkResult drawFrame(const engine::Camera& camera = {}, std::span<const engine::Draw> draws = {},
                       engine::PointLight light = {}, const engine::Lighting& lighting = {},
                       const char* capture = nullptr, const engine::InstanceScene& population = {});

private:
    bool scene_        = false;
    VkResult terminal_ = VK_SUCCESS;
    VkResult rebuild();
    VkResult render(const engine::Camera&, std::span<const engine::Draw>, engine::PointLight,
                    const engine::Lighting&, const char*, const engine::InstanceScene&);
};
