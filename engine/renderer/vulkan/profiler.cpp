#include "vulkan/profiler.h"

#include "vulkan/check.h"
#include "vulkan/instancing.h"

namespace gpu {
VkResult FrameProfiler::enable(VkDevice device, engine::profile::Detail detail) {
    if (enabled()) return detail == detail_ ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
    if (stats.submitted) return VK_ERROR_INITIALIZATION_FAILED;
    if (stats.timestamp_bits && detail != engine::profile::Detail::cpu) {
        const VkQueryPoolCreateInfo info{
            .sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType  = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = stats.frames_in_flight *
                          (detail == engine::profile::Detail::shadows ? maxQueries : 2u)};
        VK_TRY(vkCreateQueryPool(device, &info, nullptr, &timestamps));
    }
    detail_ = detail;
    return VK_SUCCESS;
}

void FrameProfiler::clear(VkDevice device) {
    vkDestroyQueryPool(device, timestamps, nullptr);
}
void FrameProfiler::begin(VkCommandBuffer cmd, uint32_t slot) {
    slot_ = slot;
    if (detailed()) measurements_[slot_].shadows = {};
    if (!timestamps) return;
    vkCmdResetQueryPool(cmd, timestamps, base(slot_), stride());
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, timestamps, base(slot_));
}
void FrameProfiler::boundary(VkCommandBuffer cmd, uint32_t index) const {
    if (timestamps)
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, timestamps,
                             base(slot_) + index);
}
engine::profile::ShadowStats* FrameProfiler::beginShadows(VkCommandBuffer cmd, uint32_t count) {
    if (!detailed() || !count || count > engine::profile::ShadowStats::capacity) return nullptr;
    auto& shadows = measurements_[slot_].shadows;
    shadows.count = count;
    boundary(cmd, 1);
    return &shadows;
}
void FrameProfiler::endCascade(VkCommandBuffer cmd, uint32_t index) const {
    boundary(cmd, 2 + index);
}
void FrameProfiler::end(VkCommandBuffer cmd) const {
    boundary(cmd, activeQueries(slot_) - 1);
}
void FrameProfiler::submitted(uint64_t submission) {
    if (enabled()) measurements_[slot_].pending = submission;
}

VkResult FrameProfiler::collect(VkDevice device, uint32_t index, Instancing& instances,
                                engine::profile::Frame& result) {
    auto& [shadows, pending] = measurements_[index];
    if (!pending) return VK_SUCCESS;
    if (timestamps) {
        // Read only markers actually written by the last successful submission.
        // Zero, one and three shadow passes can alternate on successive frames.
        uint64_t ticks[maxQueries]{};
        VK_TRY(vkGetQueryPoolResults(device, timestamps, base(index), activeQueries(index),
                                     sizeof(ticks), ticks, sizeof(uint64_t),
                                     VK_QUERY_RESULT_64_BIT));
        auto elapsed = [&](uint32_t first, uint32_t last) {
            return engine::profile::timestamp_ms(ticks[first], ticks[last], stats.timestamp_bits,
                                                 stats.timestamp_period_ns);
        };
        result.previous_gpu_ms = elapsed(0, activeQueries(index) - 1);
        if (shadows.count) {
            shadows.gpu_ms = elapsed(1, 1 + shadows.count);
            for (uint32_t i = 0; i < shadows.count; ++i)
                shadows.cascades[i].gpu_ms = elapsed(1 + i, 2 + i);
        }
    }
    if (detailed()) result.previous_shadows = shadows;
    VK_TRY(instances.collect(device, result));
    result.completed_submission = pending;
    pending                     = 0;
    return VK_SUCCESS;
}

}  // namespace gpu
