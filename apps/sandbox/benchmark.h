#pragma once

#include <format>
#include <iostream>
#include <string_view>
#include <vector>

#include "controls.h"
#include "engine/engine.h"

namespace benchmark {
constexpr unsigned warmup = 60, frames = 240;
struct Sample {
    double frame_ms;
    engine::profile::Frame scopes;
};

// Keep parsing, statistics, the final GPU wait and output out of the measured loop.
template <class Update>
int run(engine::Engine& app, bool enabled, size_t draws, Update update) {
    using namespace engine;
    if (enabled && !app.enable_profiling()) return 1;
    std::vector<Sample> samples(frames);
    const auto start = app.stats();
    Input input;
    uint64_t completed = start.submitted;
    auto record        = [&](const profile::Frame& result) {
        if (!result.completed_submission) return true;
        if (result.completed_submission != ++completed) return false;
        const auto i = completed - start.submitted - 1;
        if (i >= warmup) samples[i - warmup].scopes.previous_gpu_ms = result.previous_gpu_ms;
        return true;
    };
    for (unsigned i = 0; i < warmup + frames; ++i) {
        auto begin = profile::Clock::now();
        if (!app.poll(input) || input.pressed(sandbox::Bindings{}.quit) || !update(float(i) / 60.f))
            return 1;
        const double ms  = profile::elapsed_ms(begin);
        const auto stats = app.stats();
        if (stats.submitted != start.submitted + i + 1 || start.width != stats.width ||
            start.height != stats.height) {
            std::cerr << R"({"event":"invalid_frame","reason":"resize_or_skipped_submission"})"
                      << '\n';
            return 1;
        }
        if (i >= warmup && i < warmup + frames) samples[i - warmup] = {ms, stats.frame};
        if (!record(stats.frame)) return 1;
    }
    if (enabled) {
        std::vector<profile::Frame> remaining;
        if (!app.drain_profiles(remaining)) return 1;
        for (const auto& result : remaining)
            if (!record(result)) return 1;
        if (completed != start.submitted + warmup + frames) return 1;
    }

    const auto stats  = app.stats();
    const auto& alloc = stats.device_memory;
    std::cout
        << std::format(
               R"({{"event":"run","build":"{}","compiler":"{}","profile":{},"width":{},"height":{},"draws":{},"warmup":{},"frames":{},"timestamp_bits":{},"period_ns":{},"allocations":{},"live_allocations":{},"live_bytes":{},"peak_bytes":{},"loop_allocations":{}}})",
               BUILD_CONFIG, BUILD_COMPILER, enabled, stats.width, stats.height, draws, warmup,
               frames, stats.timestamp_bits, stats.timestamp_period_ns, alloc.count, alloc.live,
               alloc.bytes, alloc.peak_bytes, alloc.count - start.device_memory.count)
        << '\n';
    for (const auto& sample : samples) {
        const auto& s  = sample.scopes;
        const auto gpu = s.previous_gpu_ms ? std::format("{}", *s.previous_gpu_ms) : "null";
        std::cout
            << std::format(
                   R"({{"event":"frame","frame_ms":{},"fence_ms":{},"acquire_ms":{},"record_ms":{},"submit_ms":{},"present_ms":{},"gpu_ms":{}}})",
                   sample.frame_ms, s.fence_ms, s.acquire_ms, s.record_ms, s.submit_ms,
                   s.present_ms, gpu)
            << '\n';
    }
    return 0;
}
}  // namespace benchmark
