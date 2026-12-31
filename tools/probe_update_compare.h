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
    const auto* prior = light.probe_rays->update->feedback ? previous : nullptr;
    const auto cpu =
        tracer.light_probe_rays(settings, light, hits.directions, {}, prior, hits.placements);
    const auto count = settings.grid.size();
    if (hits.placements.size() != (light.probe_rays->update->classify ? count : 0))
        throw std::runtime_error("Incomplete probe placement readback");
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

    const auto replay = trace::blend_probe_rays(settings, gpu.rays, hits.directions, previous,
                                                workers, hits.placements);
    Differences lightMap, mean, square;
    for (size_t i = 0; i < gpu.volume->data().size(); ++i) {
        const auto& x = replay->data()[i];
        const auto& y = gpu.volume->data()[i];
        if (x.placement != y.placement ||
            (previous && previous->data()[i].placement != y.placement))
            throw std::runtime_error("Probe placement changed in a static scene");
        for (size_t k = 0; k < x.light.size(); ++k) {
            const auto& a    = x.light[k];
            const auto& b    = y.light[k];
            const auto index = i * x.light.size() + k;
            lightMap.rgb(a.sky, b.sky, index);
            lightMap.rgb(a.bounce, b.bounce, index);
            lightMap.rgb(a.emitters, b.emitters, index);
            lightMap.add(a.sky_occlusion, b.sky_occlusion, index);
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

// Compare placement independently. Lighting and filtering are replayed at the
// actual GPU origins so a single ambiguous boundary can't hide another error.
inline void placements(const fs::path& path, const trace::PathTracer& tracer,
                       const ProbeRaySettings& settings, const ProbeVolume& volume) {
    const auto expected = tracer.place_probes(settings);
    auto out            = rays::file(path / "probe-placements.csv");
    out << "probe,x,y,z,state,dx,dy,dz,cpu_state,cpu_dx,cpu_dy,cpu_dz\n";
    const auto [nx, ny, nz] = settings.grid.counts;
    unsigned differences    = 0;
    auto write              = [&](const ProbePlacement& p) {
        static constexpr const char* states[] = {"valid", "relocated", "inactive"};
        const auto o                          = p.offset;
        out << ',' << states[uint32_t(p.state)] << ',' << o.x << ',' << o.y << ',' << o.z;
    };
    for (uint32_t i = 0; i < expected.size(); ++i) {
        const auto& p = volume.data()[i].placement;
        out << i << ',' << i % nx << ',' << i / nx % ny << ',' << i / nx / ny;
        write(p);
        write(expected[i]);
        out << '\n';
        differences += p != expected[i];
    }
    out.close();
    const auto counts = volume.counts();
    std::cout << "Valid " << counts.valid << "   relocated " << counts.relocated << "   inactive "
              << counts.inactive << "   CPU placement disagreements " << differences << "\n";
}

enum class Mode { firstHit, feedback, states };

inline ProbeUpdate options(Mode mode) {
    ProbeUpdate update;
    update.feedback = mode != Mode::firstHit;
    update.classify = mode == Mode::states;
    update.adaptive = false;  // Preserve the fixed-history controls.
    return update;
}

inline LiveProbes study(Raster& raster, Lighting lighting, const trace::PathTracer& tracer,
                        const ProbeGrid& grid, uint32_t seed, uint32_t frames, unsigned workers,
                        const fs::path& root, Mode mode) {
    LiveProbes result;
    auto update     = options(mode);
    auto timings    = rays::file(root / "live-timing.csv");
    auto validation = rays::file(root / "live-replay.csv");
    auto worst      = rays::file(root / "live-worst.csv");
    timings << "phase,submission,rotation,build_ms,trace_ms,light_ms,blend_ms,update_ms,scene_ms,"
               "frame_ms,upload_bytes";
    if (update.classify) timings << ",classify_ms,valid,relocated,inactive,primary_rays";
    timings << '\n';
    validation << "rotation,field,samples,channels,mae,rmse,max_abs,max_scaled,above,worst_index\n";
    worst << "rotation,field,probe,lane,draw,primitive,cpu_distance,gpu_distance,cpu_r,cpu_g,cpu_b,"
             "gpu_r,gpu_g,gpu_b\n";
    // A raster baseline has already submitted frames. Only the first
    // live trajectory builds a hierarchy for each slot.
    const auto initial   = raster.stats();
    const uint64_t start = initial.submitted;
    const auto builds    = initial.probe_rays.updated ? 0u : initial.frames_in_flight;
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
        const double build    = duration("Build probe hierarchy", pass < builds);
        const double classify = duration("Classify probes", update.classify);
        if (frame.previous_probe_states.has_value() != update.classify)
            throw std::runtime_error("Missing or unexpected probe state counts");
        const double trace = duration("Trace probe rays");
        const double light = duration("Light probe hits");
        const double blend = duration("Blend probe volume");
        if (!diagnostic &&
            (build || frame.previous_upload_bytes || duration("Read probe lighting", false) ||
             duration("Read probe hits", false)))
            throw std::runtime_error("Unexpected work in steady probe updates");
        timings << (diagnostic           ? "capture"
                          : pass < firstSteady ? "warmup"
                                               : "steady")
                << ',' << frame.completed_submission << ',' << pass << ',' << build << ',' << trace
                << ',' << light << ',' << blend << ',' << classify + trace + light + blend << ','
                << duration("Scene") << ',' << *frame.previous_gpu_ms << ','
                << frame.previous_upload_bytes;
        if (const auto c = frame.previous_probe_states) {
            if (!result.first ||
                ProbeCounts{c->valid, c->relocated, c->inactive} != result.first->counts())
                throw std::runtime_error("Probe counts disagree with captured volume");
            timings << ',' << classify << ',' << c->valid << ',' << c->relocated << ','
                    << c->inactive << ','
                    << uint64_t(diagnostic ? grid.size() : c->valid + c->relocated) *
                           ProbeRaySettings::rays_per_probe;
        }
        timings << '\n';
    };
    ProbeRayCapture paths;
    ProbeUpdateCapture output;
    ProbeRayRequest query{{grid, seed}, nullptr, &update};
    lighting.probe_rays   = &query;
    lighting.antialiasing = lighting.temporal_aa = false;
    Input input;
    for (uint32_t i = 0; i < result.updates; ++i) {
        const bool end       = i + 1 == result.updates;
        query.settings.pass  = i;
        update.reset_history = i == 0;
        query.readback       = i < 2 ? &paths : nullptr;
        update.readback      = (i < 2 || end) ? &output : nullptr;
        if (update.readback) {
            auto image = raster.sample(lighting, LightingView::beauty);
            if (i == 0) result.cold = std::move(image);
            if (end) result.accumulated = std::move(image);
        } else
            raster.submit(lighting, input);
        const auto stats = raster.stats();
        const auto& r    = stats.probe_rays;
        if (stats.submitted != start + i + 1 || !r.updated ||
            r.feedback_enabled != update.feedback || r.classified != update.classify ||
            r.probes != grid.size() || r.history_submission != (i ? start + i : 0) ||
            r.readback != (i < 2) || r.update_readback != bool(update.readback))
            throw std::runtime_error("Live lighting lost an observation or reused invalid history");
        if (i >= 2 &&
            (r.built_top || r.built_meshes || r.surface_bytes_written || r.descriptors_updated))
            throw std::runtime_error("Static scene was resubmitted during live updates");
        if (i < 2) {
            validate(validation, worst, tracer, query.settings, lighting, workers, paths, output,
                     result.first.get());
            if (!i) {
                result.first = output.volume;
                auto bytes   = rays::file(root / "live-memory.csv");
                bytes << "probes,hit_bytes,direction_bytes,radiance_bytes,volume_bytes,slots,"
                         "placement_bytes,ray_copies\n"
                      << r.probes << ',' << r.hit_bytes << ',' << r.direction_bytes << ','
                      << r.radiance_bytes << ',' << r.volume_bytes << ',' << stats.frames_in_flight
                      << ',' << r.placement_bytes << ",1\n";
                bytes.close();
            } else {
                paths  = {};
                output = {};
            }
        }
        if (end) result.last = output.volume;
        collect(stats.frame);
    }
    for (const auto& frame : raster.drain())
        collect(frame);
    if (collected != result.updates) throw std::runtime_error("Missing probe submissions");
    timings.close();
    validation.close();
    worst.close();
    if (update.classify) {
        for (size_t i = 0; i < result.first->data().size(); ++i)
            if (result.first->data()[i].placement != result.last->data()[i].placement)
                throw std::runtime_error("Probe placement drifted during capture");
        placements(root, tracer, query.settings, *result.last);
    }
    return result;
}

// Changing the feedback path may only affect reflected radiance. Check every
// stored texel, including those away from the camera, before comparing pixels.
inline void verifyPair(const ProbeVolume& a, const ProbeVolume& b, bool cold) {
    if (a.grid() != b.grid()) throw std::runtime_error("Different grids in feedback comparison");
    for (size_t i = 0; i < a.data().size(); ++i) {
        const auto& x = a.data()[i];
        const auto& y = b.data()[i];
        for (size_t k = 0; k < x.light.size(); ++k) {
            const auto& p = x.light[k];
            const auto& q = y.light[k];
            if (p.sky != q.sky || p.emitters != q.emitters || p.sky_occlusion != q.sky_occlusion ||
                (cold && p.bounce != q.bounce))
                throw std::runtime_error("Feedback changed the initial volume, sky or emission");
        }
        for (size_t k = 0; k < x.distance.size(); ++k)
            if (x.distance[k].mean != y.distance[k].mean ||
                x.distance[k].square != y.distance[k].square)
                throw std::runtime_error("Feedback changed the distance moments");
    }
}

// Repeat both trajectories after timing. Capturing individual frames here
// avoids inserting host waits and extra draws into the measured sequence.
inline void trajectory(Raster& raster, Lighting lighting, const ProbeGrid& grid, uint32_t seed,
                       Mode mode, Image ProbeCheckpoint::* target,
                       std::vector<ProbeCheckpoint>& checkpoints) {
    auto update = options(mode);
    ProbeRayRequest query{{grid, seed}, nullptr, &update};
    lighting.probe_rays   = &query;
    lighting.antialiasing = lighting.temporal_aa = false;
    lighting.lighting_view                       = LightingView::diffuse_bounce;
    Input input;
    const uint64_t start = raster.stats().submitted;
    uint32_t pass        = 0;
    for (auto& point : checkpoints) {
        while (pass < point.update) {
            query.settings.pass  = pass;
            update.reset_history = pass == 0;
            if (pass + 1 == point.update) {
                auto& image = point.*target;
                image       = raster.sample(lighting, lighting.lighting_view);
            } else
                raster.submit(lighting, input);
            const auto stats = raster.stats();
            const auto& r    = stats.probe_rays;
            if (!r.updated || r.feedback_enabled != update.feedback ||
                r.classified != update.classify ||
                r.history_submission != (pass ? start + pass : 0) ||
                stats.submitted != start + pass + 1)
                throw std::runtime_error("Missing update in feedback replay");
            ++pass;
        }
    }
}

inline LiveProbes compare(Raster& raster, Lighting lighting, const trace::PathTracer& tracer,
                          const ProbeGrid& grid, uint32_t seed, uint32_t frames, unsigned workers,
                          const fs::path& root, Mode mode) {
    if (mode == Mode::firstHit)
        return study(raster, lighting, tracer, grid, seed, frames, workers, root, mode);
    const auto baseline = mode == Mode::states ? Mode::feedback : Mode::firstHit;
    fs::create_directory(root / "control");
    auto control =
        study(raster, lighting, tracer, grid, seed, frames, workers, root / "control", baseline);
    auto result = study(raster, lighting, tracer, grid, seed, frames, workers, root, mode);
    if (mode == Mode::states) {
        result.regularFirst = std::move(control.first);
    } else {
        if (control.cold.pixels != result.cold.pixels)
            throw std::runtime_error("Feedback changed the cold frame");
        verifyPair(*control.first, *result.first, true);
        verifyPair(*control.last, *result.last, false);
    }
    result.control      = std::move(control.last);
    result.controlImage = std::move(control.accumulated);
    control             = {};
    for (uint32_t n :
         {1u, 2u, 4u, 8u, 16u, 32u, 64u, 96u, 128u, 192u, 256u, 384u, 512u, 768u, 1024u})
        if (n < result.updates) result.checkpoints.push_back({n, {}, {}});
    result.checkpoints.push_back({result.updates, {}, {}});
    trajectory(raster, lighting, grid, seed, baseline, &ProbeCheckpoint::control,
               result.checkpoints);
    trajectory(raster, lighting, grid, seed, mode, &ProbeCheckpoint::feedback, result.checkpoints);
    return result;
}
}  // namespace reference::live
