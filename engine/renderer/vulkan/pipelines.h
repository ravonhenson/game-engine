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
    struct Indexed {
        VkPipeline surface{}, prepassed{}, blended{}, maskedShadow{}, maskedDepth{};
        VkPipeline motion{}, motionDepth{}, motionBlend{};
    } indexed;
    VkPipelineLayout layout{};
    VkPipeline shadow{}, maskedShadow{}, depth{}, maskedDepth{}, prepassed{}, antialias{};
    VkPipeline motion{}, motionDepth{}, motionBlend{}, motionSky{}, temporal{}, temporalPresent{};
    bool standardCoverage(const engine::Draw& item, const engine::Lighting& lighting) const {
        const auto slot = item.material.effect.value_or(lighting.effect).slot;
        // User fragments can discard pixels or write their own depth.
        return effects.front().program.surface.empty() && effects[slot].program.surface.empty();
    }
    VkFormat format = VK_FORMAT_UNDEFINED;

    VkResult init(VkDevice device, VkFormat swapchainFormat, bool scene, const Resources& resources,
                  const Instancing::Pipeline& instances, engine::profile::RendererStats& stats);
    VkResult reloadSurface(VkDevice device, std::string path);
    void clear(VkDevice device);
};

}  // namespace gpu
