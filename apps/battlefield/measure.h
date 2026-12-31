#pragma once

#include <algorithm>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include "../../tools/render_options.h"
#include "engine/engine.h"
#include "field_probes.h"
#include "infantry.h"

namespace battlefield {
struct Workload {
    std::string_view mode = "instanced", camera, scene = "dusk";
    unsigned warmup = 20, frames = 120, fps = 120;
    double start = 0;
    render_tools::RenderOptions aa;
    bool profileGraph = false, cascades = false;

    bool dusk() const { return scene == "dusk"; }
};

struct Sample {
    double wall_ms, sample_ms;
    engine::profile::Frame frame;
    double cull_ms = 0;
};

// Re-evaluate the actual sampled transforms on the CPU, including the wall test.
// A smaller tally than frustum culling alone cannot prove correct occlusion.
struct Visibility {
    unsigned visible = 0, detailed = 0;
};
inline Visibility reference_counts(const engine::Frustum& frustum, engine::Vec3 eye,
                                   const engine::InstanceScene& scene) {
    Visibility result;
    for (const auto& unit : scene.instances) {
        const auto& model  = scene.models[unit.model];
        const auto center  = unit.position + engine::Vec3{0, model.center_y * unit.scale, 0};
        const float radius = model.radius * unit.scale;
        if (!frustum.intersects(center, radius)) continue;
        if (scene.submission == engine::Submission::GpuOcclusion &&
            std::ranges::any_of(scene.occluders,
                                [&](const auto& wall) { return wall.hides(eye, center, radius); }))
            continue;
        ++result.visible;
        const auto delta = center + eye * -1.f;
        if (dot(delta, delta) < model.lod_distance * model.lod_distance) ++result.detailed;
    }
    return result;
}

// Diagnostic capture waits for the volume. Keep it outside the timing path
// and omit inactive cells, which carry a sentinel age of full history.
template <class Draw>
void probe_history(engine::Engine& app, const Workload& run, FieldProbes& probes, Draw draw) {
    using namespace engine;
    Input input;
    ProbeUpdateCapture capture;
    std::cout << "frame,level,active,inactive,reset,short_history,full_history,limited,mean_"
                 "history,regions\n";
    for (unsigned i = 0; i < run.warmup + run.frames; ++i) {
        if (!app.poll(input) || input.pressed(Key::Escape))
            throw std::runtime_error("probe study interrupted");
        if (i == run.warmup) probes.update.readback = &capture;
        draw(run.start + double(i) / run.fps);
        if (i < run.warmup) continue;
        if (!capture.volume || capture.volume->grid() != probes.request.settings.grid)
            throw std::runtime_error("missing probe volume");
        const auto& grid = capture.volume->grid();
        const auto count = grid.cells_per_level();
        for (unsigned level = 0; level < grid.levels; ++level) {
            unsigned active = 0, reset = 0, shortHistory = 0, full = 0, limited = 0;
            double kept = 0;
            for (const auto& probe : capture.volume->data().subspan(level * count, count)) {
                if (probe.placement.state == ProbeState::inactive) continue;
                ++active;
                const auto age = probe.samples.light;
                reset += age == 1;
                shortHistory += age <= 3;
                full += age == ProbeHistoryLength::limit;
                limited += probe.samples.recovery == ProbeHistoryLength::recovery_frames;
                kept += 1. - 1. / age;
            }
            std::cout << std::format("{},{},{},{},{},{},{},{},{:.8f},{}\n", i - run.warmup + 1,
                                     level, active, count - active, reset, shortHistory, full,
                                     limited, active ? kept / active : 0.,
                                     capture.changes.regions().size());
        }
    }
    probes.update.readback = nullptr;
}

// Drive the same fractional ticks for every backend, regardless of presentation speed.
template <class Draw>
void measure(engine::Engine& app, const Recording& recording, const Workload& run,
             const engine::Camera& camera, engine::InstanceScene scene, Draw draw) {
    using namespace engine;
    if (!app.enable_profiling(run.profileGraph ? profile::Detail::graph : profile::Detail::frame))
        throw std::runtime_error("profiling unavailable");
    const auto first = app.stats();
    auto allocated   = first.device_memory.count;
    std::vector<Sample> samples(run.frames);
    Input input;
    uint64_t completed = first.submitted;
    auto record        = [&](const profile::Frame& result) {
        if (!result.completed_submission) return;
        if (result.completed_submission != ++completed)
            throw std::runtime_error("missing or out-of-order frame timings");
        const auto i = completed - first.submitted - 1;
        if (i < run.warmup) return;
        if (!result.previous_gpu_ms || !result.previous_instances ||
            result.previous_instances->supplied != recording.players())
            throw std::runtime_error("missing GPU or population sample");
        auto& frame              = samples[i - run.warmup].frame;
        frame.previous_gpu_ms    = result.previous_gpu_ms;
        frame.previous_instances = result.previous_instances;
        if (!result.previous_geometry) throw std::runtime_error("missing geometry counts");
        frame.previous_geometry = result.previous_geometry;
        for (const auto& pass : result.previous_passes)
            if (pass.name == "Instance cull" || pass.name == "Geometry visibility" ||
                pass.name == "Build indirect draws" || pass.name == "Geometry occlusion" ||
                pass.name == "Build visible draws") {
                if (!pass.gpu_ms) throw std::runtime_error("missing visibility timestamp");
                samples[i - run.warmup].cull_ms += *pass.gpu_ms;
            }
    };
    for (unsigned i = 0; i < run.warmup + run.frames; ++i) {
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
        record(stats.frame);
    }
    std::vector<profile::Frame> remaining;
    if (!app.drain_profiles(remaining)) throw std::runtime_error("timing drain failed");
    for (const auto& result : remaining)
        record(result);
    if (completed != first.submitted + run.warmup + run.frames)
        throw std::runtime_error("incomplete frame timings");
    const auto stats = app.stats();
    const auto& mem  = stats.device_memory;
    std::cout
        << std::format(
               R"({{"event":"run","mode":"{}","camera":"{}","scene":"{}","build":"{}","compiler":"{}","width":{},"height":{},"players":{},"seed":{},"ticks":{},"checksum":"{:016x}","start":{},"fps":{},"warmup":{},"frames":{},"snapshot_bytes":{},"device_bytes":{},"instance_bytes":{},"loop_allocations":{},"frames_in_flight":{},"timestamp_bits":{},"period_ns":{},"aa":"{}","scale":{},"geometry":"{}","graph_profile":{},"cascades":{},"live_probes":{}}})",
               run.mode, run.camera, run.scene, BUILD_CONFIG, BUILD_COMPILER, stats.width,
               stats.height, recording.players(), recording.seed(), recording.ticks(),
               recording.checksum(), run.start, run.fps, run.warmup, run.frames, recording.bytes(),
               mem.bytes, samples.front().frame.previous_instances->buffer_bytes,
               mem.count - allocated, stats.frames_in_flight, stats.timestamp_bits,
               stats.timestamp_period_ns, run.aa.name(), run.aa.scale, run.aa.geometryName(),
               run.profileGraph, run.cascades, stats.probe_rays.updated)
        << '\n';
    // Keep reference work out of all timed frames and avoid changing the caller's scene.
    const auto graph = app.inspect_graph();
    const float guard =
        run.aa.temporal() ? 1.f + 1.f / std::min(graph.render_width, graph.render_height) : 1.f;
    const Frustum frustum(view_projection(camera.position, camera.yaw, camera.pitch,
                                          float(stats.width) / stats.height, camera.nearest,
                                          camera.farthest, camera.focal_length / guard));
    std::vector<Instance> reference(recording.players());
    scene.instances = reference;
    for (unsigned i = 0; i < samples.size(); ++i) {
        sample_armies(recording, run.start + double(i + run.warmup) / run.fps, reference,
                      run.dusk());
        const auto expected      = reference_counts(frustum, camera.position, scene);
        const auto& sample       = samples[i];
        const auto& f            = sample.frame;
        const auto& pop          = *f.previous_instances;
        const auto& g            = *f.previous_geometry;
        uint64_t shadowTriangles = 0, shadowObjects = 0, shadowDraws = 0, shadowCalls = 0;
        for (const auto& view : g.shadows) {
            shadowTriangles += view.triangles;
            shadowObjects += view.objects;
            shadowDraws += view.draws;
            shadowCalls += view.calls;
        }
        std::cout
            << std::format(
                   R"({{"event":"frame","wall_ms":{},"sample_ms":{},"prepare_ms":{},"record_ms":{},"submit_ms":{},"fence_ms":{},"acquire_ms":{},"present_ms":{},"gpu_ms":{},"visible":{},"detailed":{},"draws":{},"reference_visible":{},"reference_detailed":{},"camera_calls":{},"camera_draws":{},"camera_triangles":{},"prepass_triangles":{},"shadow_calls":{},"shadow_draws":{},"shadow_objects":{},"shadow_triangles":{},"cull_ms":{}}})",
                   sample.wall_ms, sample.sample_ms, f.instances_ms, f.record_ms, f.submit_ms,
                   f.fence_ms, f.acquire_ms, f.present_ms, *f.previous_gpu_ms, pop.visible,
                   pop.detailed, pop.draws, expected.visible, expected.detailed, g.camera.calls,
                   g.camera.draws, g.camera.triangles, g.prepass.triangles, shadowCalls,
                   shadowDraws, shadowObjects, shadowTriangles, sample.cull_ms)
            << '\n';
    }
}
}  // namespace battlefield
