#pragma once

#include "probe_compare.h"
#include "probe_ray_compare.h"

namespace reference::live {
using namespace engine;
struct Differences {
    uint64_t samples{}, channels{}, above{};
    double total{}, squares{}, maximum{}, relative{};
    uint64_t worst{};
    void add(float expected, float measured, uint64_t index, double scale = 1.) {
        if (!std::isfinite(expected) || !std::isfinite(measured))
            throw std::runtime_error("Nonfinite probe comparison");
        const double delta      = std::abs(double(measured) - expected);
        const double normalized = delta / std::max(scale, std::abs(double(expected)));
        total += delta;
        squares += delta * delta;
        if (delta > maximum) {
            maximum = delta;
            worst   = index;
        }
        relative = std::max(relative, normalized);
        above += normalized > .0001;
        ++channels;
    }
    void rgb(Vec3 a, Vec3 b, uint64_t index) {
        add(a.x, b.x, index);
        add(a.y, b.y, index);
        add(a.z, b.z, index);
        ++samples;
    }
    void report(std::ostream& output, uint32_t pass, const char* field) const {
        const auto count = std::max<uint64_t>(channels, 1);
        output << pass << ',' << field << ',' << samples << ',' << channels << ',' << total / count
               << ',' << std::sqrt(squares / count) << ',' << maximum << ',' << relative << ','
               << above << ',' << worst << '\n';
    }
};

// First compare independent CPU intersection, material evaluation and shadow rays.
// Then supply the GPU observations to CPU convolution to isolate filter error.
inline void validate(std::ostream& output, std::ostream& worst, const trace::PathTracer& tracer,
                     const ProbeRaySettings& settings, const Lighting& light, unsigned workers,
                     const ProbeRayCapture& hits, const ProbeUpdateCapture& gpu,
                     const ProbeVolume* previous) {
    const auto n = size_t(settings.grid.size()) * ProbeRaySettings::rays_per_probe;
    if (gpu.rays.size() != n || !gpu.volume || hits.directions.size() != n || hits.hits.size() != n)
        throw std::runtime_error("Incomplete live probe readback");
    const auto cpu = tracer.light_probe_rays(settings, light, hits.directions);
    Differences sky, bounce, glow, visibility;
    for (size_t i = 0; i < n; ++i) {
        const auto& a = cpu[i];
        const auto& b = gpu.rays[i];
        if (hits.hits[i].distance != b.distance)
            throw std::runtime_error("Lighting read the wrong ray");
        const bool miss = a.distance < 0;
        visibility.add(float(miss), float(b.distance < 0), i);
        ++visibility.samples;
        if (miss != (b.distance < 0)) continue;
        if (miss)
            sky.rgb(a.light, b.light, i);
        else {
            bounce.rgb(a.light, b.light, i);
            glow.rgb(a.emission, b.emission, i);
        }
    }
    const uint32_t pass = settings.pass;
    visibility.report(output, pass, "hit_sky");
    sky.report(output, pass, "ray_sky");
    bounce.report(output, pass, "ray_reflected");
    glow.report(output, pass, "ray_emission");
    auto point = [&](const Differences& diff, const char* tag, bool emission = false) {
        if (!diff.samples || !diff.maximum) return;
        const auto i   = diff.worst;
        const auto a   = emission ? cpu[i].emission : cpu[i].light;
        const auto b   = emission ? gpu.rays[i].emission : gpu.rays[i].light;
        const auto hit = hits.hits[i];
        worst << pass << ',' << tag << ',' << i / 64 << ',' << i % 64 << ',' << hit.draw_index
              << ',' << hit.primitive << ',' << cpu[i].distance << ',' << hit.distance << ',' << a.x
              << ',' << a.y << ',' << a.z << ',' << b.x << ',' << b.y << ',' << b.z << '\n';
    };
    point(sky, "sky");
    point(bounce, "reflected");
    point(glow, "emission", true);

    const auto replay =
        trace::blend_probe_rays(settings, gpu.rays, hits.directions, previous, workers);
    Differences lightMap, mean, square;
    for (size_t i = 0; i < gpu.volume->data().size(); ++i) {
        const auto& x = replay->data()[i];
        const auto& y = gpu.volume->data()[i];
        for (size_t k = 0; k < x.light.size(); ++k) {
            const auto& a    = x.light[k];
            const auto& b    = y.light[k];
            const auto index = i * x.light.size() + k;
            lightMap.rgb(a.sky, b.sky, index);
            lightMap.rgb(a.bounce, b.bounce, index);
            lightMap.rgb(a.emitters, b.emitters, index);
        }
        const auto spacing = double(settings.grid.spacing);
        for (size_t k = 0; k < x.distance.size(); ++k) {
            const auto a = x.distance[k], b = y.distance[k];
            const auto index = i * x.distance.size() + k;
            mean.add(a.mean, b.mean, index, spacing);
            square.add(a.square, b.square, index, spacing * spacing);
            ++mean.samples;
            ++square.samples;
        }
    }
    lightMap.report(output, pass, "filter_light");
    mean.report(output, pass, "filter_distance");
    square.report(output, pass, "filter_square");
    std::cout << "Rotation " << pass << "   hit/sky disagreements " << visibility.above
              << "   reflected MAE " << bounce.total / std::max<uint64_t>(1, bounce.channels)
              << "   filter relative max "
              << std::max({lightMap.relative, mean.relative, square.relative}) << "\n";
    if (lightMap.above || mean.above || square.above)
        throw std::runtime_error("GPU convolution or temporal blend differs from CPU replay");
}

inline LiveProbes study(Raster& raster, Lighting lighting, const trace::PathTracer& tracer,
                        const ProbeGrid& grid, uint32_t seed, uint32_t frames, unsigned workers,
                        const fs::path& root) {
    LiveProbes result;
    auto timings    = rays::file(root / "live-timing.csv");
    auto validation = rays::file(root / "live-replay.csv");
    auto worst      = rays::file(root / "live-worst.csv");
    timings << "phase,submission,rotation,build_ms,trace_ms,light_ms,blend_ms,update_ms,scene_ms,"
               "frame_ms,upload_bytes\n";
    validation << "rotation,field,samples,channels,mae,rmse,max_abs,max_scaled,above,worst_index\n";
    worst << "rotation,field,probe,lane,draw,primitive,cpu_distance,gpu_distance,cpu_r,cpu_g,cpu_b,"
             "gpu_r,gpu_g,gpu_b\n";
    const uint64_t start = raster.stats().submitted;
    // Two synchronous diagnostic rotations, warm up, time ordinary updates,
    // then capture one further observation for visual inspection.
    constexpr uint32_t warm = 24, firstSteady = warm + 2;
    result.updates     = firstSteady + frames + 1;
    uint64_t collected = 0;
    auto collect       = [&](const profile::Frame& frame) {
        if (frame.completed_submission <= start) return;
        if (frame.completed_submission != start + 1 + collected || !frame.previous_gpu_ms)
            throw std::runtime_error("Incomplete live probe timings");
        const auto pass = collected++;
        auto duration   = [&](const char* name, bool required = true) {
            const auto entry =
                std::ranges::find(frame.previous_passes, name, &profile::PassTiming::name);
            if (entry == frame.previous_passes.end() && !required) return 0.;
            if (entry == frame.previous_passes.end() || !entry->gpu_ms)
                throw std::runtime_error(std::string("Missing GPU pass time for ") + name);
            return *entry->gpu_ms;
        };
        const bool diagnostic = pass < 2 || pass + 1 == result.updates;
        const double build    = duration("Build probe hierarchy", pass < 2);
        const double trace    = duration("Trace probe rays");
        const double light    = duration("Light probe hits");
        const double blend    = duration("Blend probe volume");
        if (!diagnostic &&
            (build || frame.previous_upload_bytes || duration("Read probe lighting", false) ||
             duration("Read probe hits", false)))
            throw std::runtime_error("Unexpected work in steady probe updates");
        timings << (diagnostic           ? "capture"
                          : pass < firstSteady ? "warmup"
                                               : "steady")
                << ',' << frame.completed_submission << ',' << pass << ',' << build << ',' << trace
                << ',' << light << ',' << blend << ',' << trace + light + blend << ','
                << duration("Scene") << ',' << *frame.previous_gpu_ms << ','
                << frame.previous_upload_bytes << '\n';
    };
    ProbeRayCapture paths;
    ProbeUpdateCapture output;
    ProbeUpdate update;
    ProbeRayRequest query{{grid, seed}, nullptr, &update};
    lighting.probe_rays   = &query;
    lighting.antialiasing = lighting.temporal_aa = false;
    Input input;
    for (uint32_t i = 0; i < result.updates; ++i) {
        const bool end      = i + 1 == result.updates;
        query.settings.pass = i;
        query.readback      = i < 2 ? &paths : nullptr;
        update.readback     = (i < 2 || end) ? &output : nullptr;
        if (update.readback) {
            auto image = raster.sample(lighting, LightingView::beauty);
            if (i == 0) result.cold = std::move(image);
            if (end) result.accumulated = std::move(image);
        } else
            raster.submit(lighting, input);
        const auto stats = raster.stats();
        const auto& r    = stats.probe_rays;
        if (stats.submitted != start + i + 1 || !r.updated || r.probes != grid.size() ||
            r.history_submission != (i ? start + i : 0) || r.readback != (i < 2) ||
            r.update_readback != bool(update.readback))
            throw std::runtime_error("Live lighting lost an observation or reused invalid history");
        if (i >= 2 &&
            (r.built_top || r.built_meshes || r.surface_bytes_written || r.descriptors_updated))
            throw std::runtime_error("Static scene was resubmitted during live updates");
        collect(stats.frame);
        if (i < 2) {
            validate(validation, worst, tracer, query.settings, lighting, workers, paths, output,
                     result.first.get());
            if (!i) {
                result.first = output.volume;
                auto bytes   = rays::file(root / "live-memory.csv");
                bytes << "probes,hit_bytes,direction_bytes,radiance_bytes,volume_bytes,slots\n"
                      << r.probes << ',' << r.hit_bytes << ',' << r.direction_bytes << ','
                      << r.radiance_bytes << ',' << r.volume_bytes << ',' << stats.frames_in_flight
                      << '\n';
                bytes.close();
            } else {
                paths  = {};
                output = {};
            }
        }
        if (end) result.last = output.volume;
    }
    for (const auto& frame : raster.drain())
        collect(frame);
    if (collected != result.updates) throw std::runtime_error("Missing probe submissions");
    timings.close();
    validation.close();
    worst.close();
    return result;
}
}  // namespace reference::live
