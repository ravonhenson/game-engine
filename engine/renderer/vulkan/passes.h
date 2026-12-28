#pragma once
#include <functional>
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
    const Instancing& instances;
    const FrameProfiler& profiler;
    const engine::Lighting& lighting;
    bool scene;
    const std::function<void(VkCommandBuffer)>& overlay;

    VkResult record(uint32_t imageIndex, std::span<const engine::Draw> draws, VkBuffer readback);

private:
    void drawShadow(std::span<const engine::Draw> draws);
    void toneMap(uint32_t index);
    void drawScene(uint32_t imageIndex, std::span<const engine::Draw> draws);
};

}  // namespace gpu
