#include "vulkan/profiler.h"

#include "vulkan/check.h"
#include "vulkan/instancing.h"

namespace gpu {
VkResult FrameProfiler::enable(VkDevice device) {
    if (enabled_) return VK_SUCCESS;
    if (stats.submitted) return VK_ERROR_INITIALIZATION_FAILED;
    if (stats.timestamp_bits) {
        const VkQueryPoolCreateInfo info{.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                         .queryType  = VK_QUERY_TYPE_TIMESTAMP,
                                         .queryCount = 2};
        VK_TRY(vkCreateQueryPool(device, &info, nullptr, &timestamps));
    }
    enabled_ = true;
    return VK_SUCCESS;
}

void FrameProfiler::clear(VkDevice device) {
    vkDestroyQueryPool(device, timestamps, nullptr);
}
void FrameProfiler::begin(VkCommandBuffer cmd) const {
    if (!timestamps) return;
    vkCmdResetQueryPool(cmd, timestamps, 0, 2);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, timestamps, 0);
}
void FrameProfiler::end(VkCommandBuffer cmd) const {
    if (timestamps)
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, timestamps, 1);
}
void FrameProfiler::submitted() {
    ++stats.submitted;
    pending_ = enabled_;
}

VkResult FrameProfiler::collect(VkDevice device, Instancing& instances) {
    if (!pending_) return VK_SUCCESS;
    if (timestamps) {
        uint64_t ticks[2]{};
        VK_TRY(vkGetQueryPoolResults(device, timestamps, 0, 2, sizeof(ticks), ticks,
                                     sizeof(uint64_t), VK_QUERY_RESULT_64_BIT));
        stats.frame.previous_gpu_ms = engine::profile::timestamp_ms(
            ticks[0], ticks[1], stats.timestamp_bits, stats.timestamp_period_ns);
    }
    engine::profile::Scope timer(true, stats.frame.instances_ms);
    VK_TRY(instances.collect(device, stats.frame));
    pending_ = false;
    return VK_SUCCESS;
}

}  // namespace gpu
