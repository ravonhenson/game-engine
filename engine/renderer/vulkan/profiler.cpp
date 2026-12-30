#include "vulkan/profiler.h"

#include "vulkan/check.h"
#include "vulkan/clusters.h"
#include "vulkan/geometry.h"
#include "vulkan/instancing.h"

namespace gpu {
VkResult FrameProfiler::enable(VkDevice device, engine::profile::Detail detail) {
    if (enabled()) return detail == detail_ ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
    if (stats.submitted) return VK_ERROR_INITIALIZATION_FAILED;
    using enum engine::profile::Detail;
    if (detail != cpu && detail != graph) {
        const auto count = detail == shadows ? 3 + engine::profile::ShadowStats::capacity : 2u;
        for (uint32_t slot = 0; slot < stats.frames_in_flight; ++slot) {
            const auto result = reserve(device, slot, count);
            if (result != VK_SUCCESS) {
                clear(device);
                return result;
            }
        }
    }
    detail_ = detail;
    return VK_SUCCESS;
}

VkResult FrameProfiler::reserve(VkDevice device, uint32_t index, uint32_t count) {
    auto& range = queries_[index];
    if (!stats.timestamp_bits || count <= range.capacity) return VK_SUCCESS;
    if (pending(index)) return VK_NOT_READY;
    if (ticks_.size() < count) ticks_.resize(count);
    const VkQueryPoolCreateInfo info{.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                     .queryType  = VK_QUERY_TYPE_TIMESTAMP,
                                     .queryCount = count};
    VkQueryPool next{};
    VK_TRY(vkCreateQueryPool(device, &info, nullptr, &next));
    if (range.pool) vkDestroyQueryPool(device, range.pool, nullptr);
    range = {next, count};
    return VK_SUCCESS;
}
VkResult FrameProfiler::preparePasses(VkDevice device, uint32_t slot, size_t passCount) {
    if (!timesPasses()) return VK_SUCCESS;
    // Frame start, optional upload completion, then N + 1 graphics boundaries.
    if (passCount > UINT32_MAX - 3) return VK_ERROR_TOO_MANY_OBJECTS;
    measurements_[slot].passes.reserve(passCount);
    return reserve(device, slot, static_cast<uint32_t>(passCount) + 3);
}
void FrameProfiler::clear(VkDevice device) {
    for (auto& range : queries_) {
        if (range.pool) vkDestroyQueryPool(device, range.pool, nullptr);
        range = {};
    }
}
void FrameProfiler::begin(VkCommandBuffer cmd, uint32_t slot) {
    slot_ = slot;
    if (detailed()) measurements_[slot_].shadows = {};
    if (timesPasses()) {
        measurements_[slot_].passes.clear();
        measurements_[slot_].firstPass = 1;
    }
    const auto& range = queries_[slot_];
    if (!range.pool) return;
    vkCmdResetQueryPool(cmd, range.pool, 0, range.capacity);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, range.pool, 0);
}
void FrameProfiler::boundary(VkCommandBuffer cmd, uint32_t index) const {
    if (auto pool = queries_[slot_].pool)
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, pool, index);
}
void FrameProfiler::endUpload(VkCommandBuffer cmd) {
    if (!timesPasses()) return;
    boundary(cmd, 1);
    measurements_[slot_].firstPass = 2;
}
void FrameProfiler::beginPass(VkCommandBuffer cmd, const std::string& name) {
    auto& m = measurements_[slot_];
    boundary(cmd, m.firstPass + static_cast<uint32_t>(m.passes.size()));
    m.passes.push_back({name});
    start_ = engine::profile::Clock::now();
}
void FrameProfiler::endPass() {
    measurements_[slot_].passes.back().record_ms = engine::profile::elapsed_ms(start_);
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
void FrameProfiler::submitted(uint64_t submission, uint64_t uploadBytes) {
    if (!enabled()) return;
    measurements_[slot_].pending     = submission;
    measurements_[slot_].uploadBytes = uploadBytes;
}

VkResult FrameProfiler::collect(VkDevice device, uint32_t index, Instancing& instances,
                                const ClusterFrame& clusters, const GeometryFrame& geometry,
                                engine::profile::Frame& result) {
    auto& [shadows, passes, pending, uploadBytes, firstPass] = measurements_[index];
    if (!pending) return VK_SUCCESS;
    if (const auto pool = queries_[index].pool) {
        // Read only markers actually written by the last successful submission.
        VK_TRY(vkGetQueryPoolResults(device, pool, 0, activeQueries(index),
                                     ticks_.size() * sizeof(uint64_t), ticks_.data(),
                                     sizeof(uint64_t), VK_QUERY_RESULT_64_BIT));
        auto elapsed = [&](uint32_t first, uint32_t last) {
            return engine::profile::timestamp_ms(ticks_[first], ticks_[last], stats.timestamp_bits,
                                                 stats.timestamp_period_ns);
        };
        result.previous_gpu_ms = elapsed(0, activeQueries(index) - 1);
        if (timesPasses()) {
            if (firstPass == 2) result.previous_upload_gpu_ms = elapsed(0, 1);
            result.previous_before_graph_ms = elapsed(firstPass - 1, firstPass);
            for (uint32_t i = 0; i < passes.size(); ++i)
                passes[i].gpu_ms = elapsed(firstPass + i, firstPass + i + 1);
        }
        if (shadows.count) {
            shadows.gpu_ms = elapsed(1, 1 + shadows.count);
            for (uint32_t i = 0; i < shadows.count; ++i)
                shadows.cascades[i].gpu_ms = elapsed(1 + i, 2 + i);
        }
    }
    if (detailed()) result.previous_shadows = shadows;
    if (timesPasses()) {
        result.previous_upload_bytes = uploadBytes;
        result.previous_passes       = passes;
        VK_TRY(clusters.collect(device, result));
    }
    VK_TRY(instances.collect(device, result));
    VK_TRY(geometry.collect(device, instances, result));
    result.completed_submission = pending;
    pending                     = 0;
    return VK_SUCCESS;
}

}  // namespace gpu
