#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace engine::profile {
using Clock = std::chrono::steady_clock;
inline double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Accumulate into a caller-owned sample. A disabled scope never reads the clock.
class Scope {
public:
    Scope(bool enabled, double& dest) : dest_(enabled ? &dest : nullptr) {
        if (dest_) start_ = Clock::now();
    }
    ~Scope() {
        if (dest_) *dest_ += elapsed_ms(start_);
    }
    Scope(const Scope&)            = delete;
    Scope& operator=(const Scope&) = delete;

private:
    double* dest_;
    Clock::time_point start_;
};

struct Allocations {
    uint64_t count = 0, live = 0, bytes = 0, peak_bytes = 0;
    void acquire(uint64_t size) {
        ++count;
        ++live;
        bytes += size;
        peak_bytes = std::max(bytes, peak_bytes);
    }
    void release(uint64_t size) {
        --live;
        bytes -= size;
    }
};

// Queue families may expose fewer than 64 bits. Durations must fit one counter cycle.
inline std::optional<double> timestamp_ms(uint64_t begin, uint64_t end, unsigned bits,
                                          double period_ns) {
    if (!bits || bits > 64 || period_ns <= 0) return {};
    const auto mask = UINT64_MAX >> (64 - bits);
    return double((end - begin) & mask) * period_ns / 1e6;
}

struct InstanceStats {
    uint32_t supplied = 0, visible = 0, detailed = 0, draws = 0;
    uint64_t buffer_bytes = 0;
};
struct Frame {
    double instances_ms = 0;
    std::optional<InstanceStats> previous_instances;
    double fence_ms = 0, acquire_ms = 0, record_ms = 0, submit_ms = 0, present_ms = 0;
    std::optional<double> previous_gpu_ms;
};
struct ResidentAssets {
    std::size_t meshes = 0, images = 0, texture_sets = 0;
    bool operator==(const ResidentAssets&) const = default;
};
struct RendererStats {
    uint64_t submitted         = 0;
    uint32_t pipelines_created = 0;
    uint32_t width = 0, height = 0, timestamp_bits = 0;
    double timestamp_period_ns = 0;
    Allocations device_memory;
    ResidentAssets assets;
    Frame frame;
};
}  // namespace engine::profile
