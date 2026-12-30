#pragma once
#include <vulkan/vulkan.h>

#include <array>
#include <optional>

#include "engine/profile.h"
#include "vulkan/context.h"

namespace gpu {

class Instancing;
class ClusterFrame;
class GeometryFrame;
class FrameProfiler {
public:
    explicit FrameProfiler(engine::profile::RendererStats& counters) : stats(counters) {}
    [[nodiscard]] bool enabled() const { return detail_.has_value(); }
    VkResult enable(VkDevice device,
                    engine::profile::Detail detail = engine::profile::Detail::frame);
    void clear(VkDevice device);
    void begin(VkCommandBuffer cmd, uint32_t slot);
    bool timesPasses() const { return detail_ == engine::profile::Detail::graph; }
    // Called after waiting for this slot and collecting its prior submission.
    VkResult preparePasses(VkDevice device, uint32_t slot, size_t passCount);
    void endUpload(VkCommandBuffer cmd);
    void beginPass(VkCommandBuffer cmd, const std::string& name);
    void endPass();
    engine::profile::ShadowStats* beginShadows(VkCommandBuffer cmd, uint32_t count);
    void endCascade(VkCommandBuffer cmd, uint32_t index) const;
    void end(VkCommandBuffer cmd) const;
    void poll() {
        if (enabled()) pollStart_ = engine::profile::Clock::now();
    }
    void presented() {
        if (pollStart_) stats.frame.poll_to_present_ms = engine::profile::elapsed_ms(*pollStart_);
    }
    void finish() { pollStart_.reset(); }
    void submitted(uint64_t submission, uint64_t uploadBytes);
    // Collect the prior use of this slot exactly once, even on a failed retry.
    bool pending(uint32_t index) const { return measurements_[index].pending != 0; }
    VkResult collect(VkDevice device, uint32_t index, Instancing& instances,
                     const ClusterFrame& clusters, const GeometryFrame& geometry,
                     engine::profile::Frame& result);

private:
    engine::profile::RendererStats& stats;
    uint32_t slot_ = 0;
    struct QueryRange {
        VkQueryPool pool{};
        uint32_t capacity{};
    };
    std::array<QueryRange, maxFramesInFlight> queries_;
    std::vector<uint64_t> ticks_;
    VkResult reserve(VkDevice device, uint32_t index, uint32_t count);
    struct Measurement {
        engine::profile::ShadowStats shadows;
        std::vector<engine::profile::PassTiming> passes;
        uint64_t pending{}, uploadBytes{};
        uint32_t firstPass = 1;
    };
    engine::profile::Clock::time_point start_;
    std::array<Measurement, maxFramesInFlight> measurements_;
    uint32_t activeQueries(uint32_t index) const {
        if (timesPasses())
            return measurements_[index].firstPass + 1 +
                   static_cast<uint32_t>(measurements_[index].passes.size());
        const auto count = measurements_[index].shadows.count;
        return count ? 3 + count : 2;
    }
    void boundary(VkCommandBuffer cmd, uint32_t index) const;
    std::optional<engine::profile::Clock::time_point> pollStart_;
    bool detailed() const { return detail_ == engine::profile::Detail::shadows; }
    std::optional<engine::profile::Detail> detail_;
};

}  // namespace gpu
