#pragma once
#include <vulkan/vulkan.h>

#include <array>
#include <optional>

#include "engine/profile.h"
#include "vulkan/context.h"

namespace gpu {

class Instancing;
class FrameProfiler {
public:
    explicit FrameProfiler(engine::profile::RendererStats& counters) : stats(counters) {}
    [[nodiscard]] bool enabled() const { return detail_.has_value(); }
    VkResult enable(VkDevice device,
                    engine::profile::Detail detail = engine::profile::Detail::frame);
    void clear(VkDevice device);
    void begin(VkCommandBuffer cmd, uint32_t slot);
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
    void submitted(uint64_t submission);
    // Collect the prior use of this slot exactly once, even on a failed retry.
    bool pending(uint32_t index) const { return measurements_[index].pending != 0; }
    VkResult collect(VkDevice device, uint32_t index, Instancing& instances,
                     engine::profile::Frame& result);

private:
    engine::profile::RendererStats& stats;
    uint32_t slot_ = 0;
    // A frame pair plus one shared boundary before, between and after tiles.
    static constexpr uint32_t maxQueries = 3 + engine::profile::ShadowStats::capacity;
    struct Measurement {
        engine::profile::ShadowStats shadows;
        uint64_t pending{};
    };
    std::array<Measurement, maxFramesInFlight> measurements_;
    uint32_t stride() const { return detailed() ? maxQueries : 2u; }
    uint32_t base(uint32_t index) const { return stride() * index; }
    uint32_t activeQueries(uint32_t index) const {
        const auto count = measurements_[index].shadows.count;
        return count ? 3 + count : 2;
    }
    void boundary(VkCommandBuffer cmd, uint32_t index) const;
    VkQueryPool timestamps{};
    std::optional<engine::profile::Clock::time_point> pollStart_;
    bool detailed() const { return detail_ == engine::profile::Detail::shadows; }
    std::optional<engine::profile::Detail> detail_;
};

}  // namespace gpu
