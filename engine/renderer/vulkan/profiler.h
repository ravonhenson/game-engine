#pragma once
#include <vulkan/vulkan.h>

#include "engine/profile.h"

namespace gpu {

class Instancing;
class FrameProfiler {
public:
    engine::profile::RendererStats stats;
    [[nodiscard]] bool enabled() const { return enabled_; }
    VkResult enable(VkDevice device);
    void clear(VkDevice device);
    void begin(VkCommandBuffer cmd) const;
    void end(VkCommandBuffer cmd) const;
    void submitted();
    // Retire exactly one successful submission, after its fence has signaled.
    VkResult collect(VkDevice device, Instancing& instances);

private:
    VkQueryPool timestamps{};
    bool enabled_ = false;
    bool pending_ = false;
};

}  // namespace gpu
