#pragma once
#include "vulkan/instancing.h"

namespace gpu {

struct Pipelines {
    struct Effect {
        engine::EffectProgram program;
        VkPipeline surface{}, blended{}, resolve{};
    };
    // Only slot zero owns the defaults. Other slots inherit omitted stages.
    std::vector<Effect> effects{1};
    VkPipelineLayout layout{};
    VkPipeline shadow{}, maskedShadow{}, antialias{};
    VkFormat format = VK_FORMAT_UNDEFINED;

    VkResult init(VkDevice device, VkFormat swapchainFormat, bool scene, const Resources& resources,
                  const Instancing::Pipeline& instances, engine::profile::RendererStats& stats);
    VkResult reloadSurface(VkDevice device, std::string path);
    void clear(VkDevice device);
};

}  // namespace gpu
