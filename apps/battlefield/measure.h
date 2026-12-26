#pragma once

#include <format>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include "playback.h"

namespace battlefield {
struct Workload {
    std::string_view mode = "instanced", camera = "gate";
    unsigned warmup = 20, frames = 120, fps = 120;
    double start = 0;
};

struct Sample {
    double wall_ms, sample_ms;
    engine::profile::Frame frame;
};

// Drive the same fractional ticks for every backend, regardless of presentation speed.
template <class Draw>
void measure(engine::Engine& app, const Recording& recording, const Workload& run, Draw draw) {
    using namespace engine;
    if (!app.enable_profiling()) throw std::runtime_error("profiling unavailable");
    const auto first = app.stats();
    auto allocated   = first.device_memory.count;
    std::vector<Sample> samples(run.frames);
    Input input;
    for (unsigned i = 0; i <= run.warmup + run.frames; ++i) {
        const auto begin = profile::Clock::now();
        if (!app.poll(input) || input.pressed(Key::Escape))
            throw std::runtime_error("benchmark interrupted");
        const double t         = run.start + double(i) / run.fps;
        const double sample_ms = draw(t);
        const auto wall_ms     = profile::elapsed_ms(begin);
        const auto stats       = app.stats();
        if (stats.submitted != first.submitted + i + 1 || first.width != stats.width ||
            first.height != stats.height)
            throw std::runtime_error("resize or missed submission during benchmark");
        if (i < run.warmup) allocated = stats.device_memory.count;
        if (i >= run.warmup && i < run.warmup + run.frames)
            samples[i - run.warmup] = {wall_ms, sample_ms, stats.frame};
        // One final submission retires the last measured frame through its normal fence.
        if (i > run.warmup) {
            auto& frame              = samples[i - run.warmup - 1].frame;
            frame.previous_gpu_ms    = stats.frame.previous_gpu_ms;
            frame.previous_instances = stats.frame.previous_instances;
            if (!frame.previous_gpu_ms || !frame.previous_instances ||
                frame.previous_instances->supplied != recording.players())
                throw std::runtime_error("missing GPU or population sample");
        }
    }
    const auto stats = app.stats();
    const auto& mem  = stats.device_memory;
    std::cout
        << std::format(
               R"({{"event":"run","mode":"{}","camera":"{}","build":"{}","compiler":"{}","width":{},"height":{},"players":{},"seed":{},"ticks":{},"checksum":"{:016x}","start":{},"fps":{},"warmup":{},"frames":{},"snapshot_bytes":{},"device_bytes":{},"instance_bytes":{},"loop_allocations":{},"timestamp_bits":{},"period_ns":{}}})",
               run.mode, run.camera, BUILD_CONFIG, BUILD_COMPILER, stats.width, stats.height,
               recording.players(), recording.seed(), recording.ticks(), recording.checksum(),
               run.start, run.fps, run.warmup, run.frames, recording.bytes(), mem.bytes,
               samples.front().frame.previous_instances->buffer_bytes, mem.count - allocated,
               stats.timestamp_bits, stats.timestamp_period_ns)
        << '\n';
    for (const auto& sample : samples) {
        const auto& f   = sample.frame;
        const auto& pop = *f.previous_instances;
        std::cout
            << std::format(
                   R"({{"event":"frame","wall_ms":{},"sample_ms":{},"prepare_ms":{},"record_ms":{},"submit_ms":{},"fence_ms":{},"acquire_ms":{},"present_ms":{},"gpu_ms":{},"visible":{},"detailed":{},"draws":{}}})",
                   sample.wall_ms, sample.sample_ms, f.instances_ms, f.record_ms, f.submit_ms,
                   f.fence_ms, f.acquire_ms, f.present_ms, *f.previous_gpu_ms, pop.visible,
                   pop.detailed, pop.draws)
            << '\n';
    }
}
}  // namespace battlefield
