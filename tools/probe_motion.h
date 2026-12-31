#pragma once

#include <chrono>
#include <future>
#include <map>
#include <set>

#include "probe_compare.h"
#include "probe_ray_compare.h"

namespace reference::motion {
using namespace engine;
using Clock = std::chrono::steady_clock;
inline double mae(const Image& a, const Image& b) {
    if (a.width != b.width || a.height != b.height || a.pixels.size() != b.pixels.size() ||
        a.pixels.empty())
        throw std::runtime_error("Incompatible motion images");
    Error error;
    for (size_t i = 0; i < a.pixels.size(); ++i)
        error.add(a.pixels[i], b.pixels[i]);
    return error.mae / (3 * error.count);
}

// CPU preparation belongs to this submission. GPU timestamps and counters
// arrive on slot retirement. Never time the diagnostic image sequence.
struct Timing {
    profile::ProbeRayStats rays;
    uint64_t id{}, allocated{};
    double cpu{}, prepare{};
};
struct Timings {
    Raster& raster;
    std::ofstream stream;
    std::vector<Timing> pending;
    uint64_t start{};
    size_t seen{};
    Timings(Raster& r, const fs::path& root) : raster(r), stream(rays::file(root / "timing.csv")) {
        stream << "case,mode,frame,submission,levels,probes,retained,exposed,regions,global,valid,"
                  "relocated,inactive,"
                  "probe_bytes,tracking_bytes,allocated_bytes,upload_bytes,cpu_ms,prepare_ms,build_"
                  "ms,classify_ms,trace_ms,light_ms,blend_ms,update_ms,frame_ms,upload_ms,before_"
                  "graph_ms,ray_copies,primary_rays\n";
    }
    void begin() {
        raster.drain();
        start = raster.stats().submitted;
        seen  = 0;
        pending.clear();
    }
    void collect(const profile::Frame& frame, std::string_view name, std::string_view mode) {
        if (frame.completed_submission <= start) return;
        if (seen >= pending.size() || pending[seen].id != frame.completed_submission ||
            !frame.previous_gpu_ms || !frame.previous_probe_states)
            throw std::runtime_error("Unpaired motion timing");
        const auto& row    = pending[seen];
        const auto& q      = row.rays;
        const auto& counts = *frame.previous_probe_states;
        if (q.probes != counts.valid + counts.inactive + counts.relocated)
            throw std::runtime_error("Incorrect motion probe counts");
        auto duration = [&](std::string_view pass, bool required = true) {
            auto it = std::ranges::find(frame.previous_passes, pass, &profile::PassTiming::name);
            if (it == frame.previous_passes.end() && !required) return 0.;
            if (it == frame.previous_passes.end() || !it->gpu_ms)
                throw std::runtime_error("Missing timing for " + std::string(pass));
            return *it->gpu_ms;
        };
        const auto place = duration("Classify probes"), trace = duration("Trace probe rays"),
                   light = duration("Light probe hits"), blend = duration("Blend probe volume");
        const auto bytes = 2 * q.volume_bytes + q.hit_bytes + q.direction_bytes + q.radiance_bytes +
                           raster.stats().frames_in_flight * q.placement_bytes;
        const auto primary =
            uint64_t(counts.valid + counts.relocated) * ProbeRaySettings::rays_per_probe;
        stream << name << ',' << mode << ',' << seen + 1 << ',' << row.id << ',' << q.levels << ','
               << q.probes << ',' << q.retained << ',' << q.exposed << ',' << q.change_regions
               << ',' << q.global_change << ',' << counts.valid << ',' << counts.relocated << ','
               << counts.inactive << ',' << bytes << ',' << q.tracking_bytes << ',' << row.allocated
               << ',' << frame.previous_upload_bytes << ',' << row.cpu << ',' << row.prepare << ','
               << duration("Build probe hierarchy", false) << ',' << place << ',' << trace << ','
               << light << ',' << blend << ',' << (place + trace + light + blend) << ','
               << *frame.previous_gpu_ms << ',' << frame.previous_upload_gpu_ms.value_or(0.) << ','
               << frame.previous_before_graph_ms.value_or(0.) << ",1," << primary << '\n';
        ++seen;
    }
    void sample(Clock::time_point before, std::string_view name, std::string_view mode) {
        const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - before).count();
        auto s        = raster.stats();
        const auto& r = s.probe_rays;
        if (!r.updated || r.readback || r.update_readback || r.probes != r.retained + r.exposed ||
            (r.retained && r.history_submission + 1 != s.submitted))
            throw std::runtime_error("Invalid timed motion update");
        pending.push_back({r, s.submitted, s.device_memory.bytes, ms, s.frame.instances_ms});
        collect(s.frame, name, mode);
    }
    void finish(std::string_view name, std::string_view mode) {
        for (const auto& f : raster.drain())
            collect(f, name, mode);
        if (seen != pending.size()) throw std::runtime_error("Lost motion timings");
        stream.flush();
    }
};

struct Study {
    Raster& raster;
    const ModelInfo& info;
    const trace::Settings settings;
    const Camera camera;
    Lighting light;
    const ProbeGrid fixed;
    const unsigned frames, workers, samples, batch;
    const fs::path root;
    Timings timing;
    Input input{};
    ProbeUpdate update;
    ProbeRayRequest query;
    std::ofstream progress, route;
    Study(Raster& r, const ModelInfo& model, trace::Settings s, Camera eye, Lighting l,
          unsigned resolution, unsigned count, unsigned threads, unsigned spp, unsigned batchSize,
          fs::path out)
        : raster(r),
          info(model),
          settings(s),
          camera(eye),
          light(l),
          fixed(fitProbes(model, resolution)),
          frames(count),
          workers(threads),
          samples(spp),
          batch(std::min(batchSize, 4u)),
          root(std::move(out)),
          timing(r, root),
          query{{fixed, s.seed}, nullptr, &update},
          progress(rays::file(root / "changes.csv")),
          route(rays::file(root / "route.csv")) {
        light.antialiasing = light.temporal_aa = false;
        light.light_mode                       = LightMode::clustered;
        // Present a real first frame before the CPU reference starts.
        raster.submit(light, input);
        light.probe_rays = &query;
        progress << "case,mode,frame,age,mae,drift,luminance,path_mae,image\n";
        route << "mode,frame,action,eye_x,eye_y,eye_z,focal,x,y,z,spacing,levels,probes,retained,"
                 "exposed,drift,path_mae,image\n";
    }
    void poll() {
        if (!raster.device().poll(input)) throw std::runtime_error("Reference capture interrupted");
    }
    Image sample(LightingView view) {
        poll();
        return raster.sample(light, view);
    }
    // Building large CPU hierarchies and rendering even a single batch
    // can take seconds. Keep window events on the caller's thread. A closed
    // window only has to wait for the current batch to finish.
    template <class Work>
    auto offline(Work work) {
        poll();
        auto task = std::async(std::launch::async, std::move(work));
        while (task.wait_for(std::chrono::milliseconds(80)) != std::future_status::ready)
            poll();
        return task.get();
    }
    void traceReference(trace::PathTracer& tracer, const Camera& eye, const Lighting& scene,
                        std::string_view name) {
        // Batches continue the same per-pixel sequence in the same order.
        tracer.reset();
        auto report = Clock::now();
        for (unsigned done = 0; done < samples;) {
            const auto take = std::min(batch, samples - done);
            offline([&] { tracer.render(eye, scene, settings, take); });
            done += take;
            const auto now = Clock::now();
            if (done == samples || now - report >= std::chrono::seconds(15)) {
                std::cout << "Reference " << name << "   " << done << "/" << samples << " spp"
                          << std::endl;
                report = now;
            }
        }
    }
    void warm(unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            query.settings.pass  = i;
            update.reset_history = i == 0;
            raster.submit(light, input);
        }
        update.reset_history = false;
    }
    void write(const std::string& name, const Image& img, float gain = 1) const {
        const float exposure = light.exposure * gain;
        save(root / name, img, exposure);
#ifdef PATH_ASSET_IO
        // Map the original linear pixels for shadow inspection. Keep one
        // PFM and avoid embedding gigabytes of floating point data in HTML.
        savePreview(root / (name + "-ev2"), img, exposure * 4);
        savePreview(root / (name + "-ev4"), img, exposure * 16);
#endif
    }

    // Four controlled edits in the built-in point room. Stream a fresh mesh
    // through the public upload API on the first changed frame, including
    // during the timed run. The path tracer uses the identical source shape.
    void edits(const trace::Scene& source) {
        const auto lighting   = light;
        const auto original   = raster.subjects();
        const auto n          = std::clamp(frames * 2, 24u, 240u);
        const auto moveFrames = std::min(16u, frames / 2);
        const auto check      = [&](unsigned f, unsigned arrival) {
            // Show individual frames during motion and the noisy early tail.
            // Keep later captures sparse even for multi-thousand-frame runs.
            return f <= arrival + 16 || f == frames || std::has_single_bit(f - arrival) ||
                   f % std::max(1u, frames / 12) == 0;
        };
        for (std::string name : {"move", "paint", "stream", "off"}) {
            const auto arrive = name == "move" ? moveFrames : 1u;
            auto scene        = source;
            auto after = info.points.at(0), before = after;
            if (name == "move") {
                before.position = {-.68f, 1.48f, .04f};
                after.position  = {.68f, 1.48f, .04f};
            } else if (name == "off")
                after.intensity = {};
            else if (name == "paint") {
                auto& m    = scene.draws.at(0).material;
                m.tint     = {.08f, .15f, .75f};
                m.emissive = {.02f, .24f, 1.6f};
            } else {
                auto d      = scene.draws.at(5);
                d.object_id = ObjectId::create();
                d.position  = {.08f, 1.56f, .12f};
                d.scale     = {.51f, .038f, .52f};
                d.yaw       = .12f;
                scene.draws.push_back(d);
            }
            auto endpoint       = lighting;
            endpoint.points     = {&after, 1};
            endpoint.probe_rays = nullptr;
            auto tracer         = offline([&] { return trace::PathTracer(scene, workers); });
            traceReference(tracer, camera, endpoint, name);
            auto path = tracer.image(trace::Layer::diffuse_bounce);
            write(name + "-path", path, 2);
            Mesh streamed{};
            PointLight point;
            light.points = {&point, 1};
            auto set     = [&](unsigned f) {
                const float t = std::min(1.f, float(f) / arrive);
                point         = f ? after : before;
                if (name == "move")
                    point.position =
                        before.position + (after.position + before.position * -1.f) * t;
                auto& objects = raster.subjects();
                if (!f) {
                    objects = original;
                    if (streamed.id && !raster.device().release_mesh(streamed))
                        throw std::runtime_error("Cannot retire test mesh");
                } else if (name == "paint") {
                    objects[0].material.tint     = scene.draws[0].material.tint;
                    objects[0].material.emissive = scene.draws[0].material.emissive;
                } else if (name == "stream" && !streamed.id) {
                    auto d           = scene.draws.back();
                    const auto& mesh = scene.meshes[d.mesh.id - 1];
                    std::vector<SurfaceVertex> vertices;
                    for (const auto& v : mesh.vertices)
                        vertices.push_back({{v.position[0], v.position[1], v.position[2]},
                                            {v.normal[0], v.normal[1], v.normal[2]},
                                            v.uv[0],
                                            v.uv[1]});
                    if (!raster.device().set_mesh(streamed, vertices, mesh.indices))
                        throw std::runtime_error("Cannot stream test mesh");
                    d.mesh             = streamed;
                    d.material.texture = raster.device().white_texture();
                    objects.push_back(d);
                }
            };
            // The steady DDGI target separates response time from the
            // renderer's residual spatial/transport error against the tracer.
            constexpr auto view = LightingView::diffuse_bounce;
            set(arrive);
            update.adaptive = false;
            warm(n);
            // Match random rotations frame by frame. Stream one scratch
            // sequence in the new run directory so memory is O(image size).
            const auto scratch = root / "settled.tmp";
            std::fstream reference;
            reference.exceptions(std::ios::badbit | std::ios::failbit);
            reference.open(scratch,
                           std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
            Image target;
            for (unsigned f = 0; f <= frames; ++f) {
                query.settings.pass = n + f;
                target              = sample(view);
                reference.write(reinterpret_cast<const char*>(target.pixels.data()),
                                std::streamsize(target.pixels.size() * sizeof(Vec3)));
                if (check(f, arrive)) write(name + "-settled-" + std::to_string(f), target, 2);
            }
            for (bool timed : {false, true})
                for (bool fast : {false, true}) {
                    std::string mode = fast ? "fast" : "fixed";
                    update.adaptive  = fast;
                    set(0);
                    warm(timed ? std::min(40u, n) : n);
                    if (timed)
                        timing.begin();
                    else
                        reference.seekg(0);
                    Image previous;
                    for (unsigned f = 0; f <= frames; ++f) {
                        if (!f && timed) continue;
                        const auto start    = Clock::now();
                        query.settings.pass = n + f;
                        if (f) set(f);
                        if (timed) {
                            raster.submit(light, input);
                            timing.sample(start, name, mode);
                            continue;
                        }
                        auto img = sample(view);
                        reference.read(reinterpret_cast<char*>(target.pixels.data()),
                                       std::streamsize(target.pixels.size() * sizeof(Vec3)));
                        std::string file;
                        if (check(f, arrive)) {
                            file = name + "-" + mode + "-" + std::to_string(f);
                            write(file, img, 2);
                        }
                        progress << name << ',' << mode << ',' << f << ','
                                 << int(f) - int(arrive) + 1 << ',' << mae(img, target) << ','
                                 << (f ? mae(img, previous) : 0) << ',' << mean(img) << ','
                                 << mae(img, path) << ',' << file << '\n';
                        previous = std::move(img);
                    }
                    if (timed) timing.finish(name, mode);
                    progress.flush();
                }
            reference.close();
            fs::remove(scratch);
            set(0);
            std::cout << "Measured " << name << " at " << frames << " updates per mode"
                      << std::endl;
        }
        light = lighting;
    }

    // Run paired tracks with no rest interval. A forced moving-light box
    // reproduces the old two-sample cap in the closed point room, while
    // fixed and adaptive receive exactly the same motion and ray rotations.
    void continuous() {
        const auto original   = light;
        auto point            = info.points.at(0);
        const unsigned count  = std::clamp(frames, 64u, 512u);
        const unsigned warmup = std::clamp(count, 64u, 160u);
        const ProbeChange forced{fixed.origin, fixed.center(fixed.size() - 1),
                                 ProbeChange::Kind::moving_light};
        auto out = rays::file(root / "continuous.csv");
        out << "case,mode,frame,step,drift,luminance,global,regions\n";
        for (bool day : {true, false}) {
            const auto name = day ? "sun" : "orbit";
            light           = original;
            point           = info.points.at(0);
            light.points    = {&point, 1};
            if (day) light.sun_radiance = {1, 1, 1};
            constexpr float radius = .4f;
            const float angle      = day ? 6.28318530718f / (24 * 60 * 60)
                                         : 2 * std::asin(fixed.spacing / (64 * radius));
            auto move              = [&](unsigned i) {
                const float a = angle * i;
                if (day)
                    light.sun_direction = {std::sin(a), std::cos(a), 0};
                else
                    point.position = {radius * std::cos(a), 1.48f, radius * std::sin(a)};
            };
            for (std::string_view mode : {"fixed", "flagged", "adaptive"}) {
                move(0);
                update.adaptive = mode != "fixed";
                update.changes  = {};
                warm(warmup);
                query.settings.pass = warmup;
                auto prior          = sample(LightingView::diffuse_bounce);
                if (mode == "flagged") update.changes = {&forced, 1};
                for (unsigned frame = 1; frame <= count; ++frame) {
                    const auto before = day ? light.sun_direction : point.position;
                    move(frame);
                    const auto delta = (day ? light.sun_direction : point.position) + before * -1.f;
                    const float step = std::sqrt(dot(delta, delta)) / (day ? 1 : fixed.spacing);
                    query.settings.pass = warmup + frame;
                    auto image          = sample(LightingView::diffuse_bounce);
                    const auto stats    = raster.stats().probe_rays;
                    out << name << ',' << mode << ',' << frame << ',' << step << ','
                        << mae(image, prior) << ',' << mean(image) << ',' << stats.global_change
                        << ',' << stats.change_regions << '\n';
                    prior = std::move(image);
                }
            }
        }
        out.close();
        update.changes = {};
        light          = original;
        std::cout << "Continuous sun and lamp tracks " << count << " updates per mode" << std::endl;
    }

    float scroll(trace::Scene scene, bool surface) {
        auto tracer = offline([&] { return trace::PathTracer(std::move(scene), workers); });
        // Use one depth for the whole route. Recasting at every frame can
        // jerk the fine grid between a near railing and a distant facade.
        const float depth   = surface ? tracer.focus_distance(camera).value_or(0) : 0;
        const unsigned zoom = frames / 3, cut = 2 * frames / 3, out = 5 * frames / 6;
        const auto size = std::max(4u, uint32_t(std::round(std::cbrt(fixed.size() / 4.5))));
        constexpr uint32_t levels = 4;
        const auto extent         = info.max + info.min * -1.f;
        const float step          = .30f * std::max({extent.x, extent.y, extent.z}) / size;
        const Vec3 right{std::cos(camera.yaw), 0, std::sin(camera.yaw)};
        std::set<unsigned> checkpoints{0u,  zoom - 1, zoom,    zoom + 1, frames / 2, cut - 1,
                                       cut, cut + 1,  out - 1, out,      out + 1,    frames};
        std::map<unsigned, Image> targets;
        auto pose = [&](unsigned f) {
            const float offset =
                f < cut ? 1.2f * float(f) / cut : -.68f * float(frames - f) / (frames - cut);
            Camera eye   = camera;
            eye.position = eye.position + right * (step * offset);
            if (f >= zoom && f < out) eye.focal_length *= 1.55f;
            return eye;
        };
        auto set = [&](unsigned f, bool nested) {
            const auto eye = pose(f);
            if (f == cut) raster.device().reset_history();
            raster.setCamera(eye);
            query.settings.grid = fixed;
            if (nested) {
                // For an external inspection camera, center the off-scene
                // axes on the subject. Preserve the world-space far level
                // during a zoom by adding one finer level at the front.
                const auto p  = eye.position;
                const auto lo = info.min, hi = info.max;
                auto axis = [](float x, float a, float b) {
                    return (x < a || x > b) ? (a + b) * .5f : x;
                };
                const Vec3 fallback{axis(p.x, lo.x, hi.x), axis(p.y, lo.y, hi.y),
                                    axis(p.z, lo.z, hi.z)};
                const auto focus =
                    depth > 0 ? p + camera_basis(eye.yaw, eye.pitch).forward * depth : fallback;
                const bool closer = f >= zoom && f < out;
                query.settings.grid =
                    ProbeGrid::around(focus, closer ? step * .5f : step, {size, size, size},
                                      levels + unsigned(closer));
            }
        };
        for (unsigned f = 0; f <= frames; ++f) {
            const auto previous = query.settings.grid;
            set(f, true);
            if (previous.origin != query.settings.grid.origin || f % std::max(1u, frames / 12) == 0)
                checkpoints.insert(f);
        }
        auto source       = light;
        source.probe_rays = nullptr;
        for (unsigned f : {0u, frames / 2, cut}) {
            traceReference(tracer, pose(f), source, "camera " + std::to_string(f));
            auto image = tracer.image();
            write("route-path-" + std::to_string(f), image);
            targets.emplace(f, std::move(image));
        }
        update.adaptive = true;
        const auto n    = std::clamp(frames, 20u, 160u);
        // Reserve the known maximum during warmup. Run timings first so a
        // diagnostic capture cannot hide a growth spike on the first zoom.
        for (bool timed : {true, false})
            for (bool nested : {false, true}) {
                const std::string mode = nested ? "nested" : "uniform";
                set(0, nested);
                update.reserve_probes = nested ? (levels + 1) * size * size * size : 0;
                warm(timed ? std::min(40u, n) : n);
                if (timed) timing.begin();
                Image previous;
                for (unsigned f = 0; f <= frames; ++f) {
                    if (timed && f == 0) continue;
                    const auto start = Clock::now();
                    set(f, nested);
                    query.settings.pass = n + f;
                    if (timed) {
                        raster.submit(light, input);
                        timing.sample(start, "route", mode);
                        continue;
                    }
                    auto img          = sample(LightingView::beauty);
                    const auto stats  = raster.stats().probe_rays;
                    const auto& g     = query.settings.grid;
                    const auto eye    = pose(f);
                    const char* event = !f              ? "start"
                                        : f == zoom     ? "zoom"
                                        : f == cut      ? "cut"
                                        : f == out      ? "wide"
                                        : stats.exposed ? "scroll"
                                                        : "pan";
                    std::string file;
                    if (checkpoints.contains(f)) {
                        file = "route-" + mode + "-" + std::to_string(f);
                        write(file, img);
                    }
                    route << mode << ',' << f << ',' << event << ',' << eye.position.x << ','
                          << eye.position.y << ',' << eye.position.z << ',' << eye.focal_length
                          << ',' << g.origin.x << ',' << g.origin.y << ',' << g.origin.z << ','
                          << g.spacing << ',' << g.levels << ',' << stats.probes << ','
                          << stats.retained << ',' << stats.exposed << ','
                          << (f ? mae(previous, img) : 0) << ',';
                    if (auto match = targets.find(f); match != targets.end())
                        route << mae(img, match->second);
                    route << ',' << file << '\n';
                    previous = std::move(img);
                }
                if (timed) timing.finish("route", mode);
                route.flush();
            }
        // Debug colors depend only on the current camera and coverage, so
        // replay them after the timed and captured histories are complete.
        for (auto f : checkpoints) {
            set(f, true);
            const auto img = sample(LightingView::probe_levels);
            save(root / ("route-levels-" + std::to_string(f)), img, 1);
        }
        std::cout << "Measured " << fixed.size() << " uniform and " << query.settings.grid.size()
                  << " nested cells across " << levels << " levels with one extra on zoom"
                  << std::endl;
        return depth;
    }
};
}  // namespace reference::motion
