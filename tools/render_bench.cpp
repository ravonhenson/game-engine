// Inspect or time a fixed view through the production renderer. No overlay,
// model loading, image readback or present wait is part of a GPU time sample.
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "bench_geometry.h"
#include "bench_lights.h"
#include "engine/engine.h"
#include "render_options.h"

namespace {
using namespace engine;
namespace fs              = std::filesystem;
using Clock               = std::chrono::steady_clock;
constexpr unsigned warmup = 30, samples = 120;

int positive(std::string_view s) {
    int result{};
    const auto end = s.data() + s.size();
    auto parsed    = std::from_chars(s.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end || result <= 0)
        throw std::invalid_argument("Expected a positive integer");
    return result;
}

struct Options {
    std::string scene, preview;
    fs::path study;
    render_tools::RenderOptions aa;
    int width = 1280, height = 720;
    size_t view    = 0;
    bool benchmark = false, shadows = true, studio = false;
    bool profileShadows = false, profileGraph = false, cullShadows = true;
    unsigned lights      = 0;
    LightMode mode       = LightMode::automatic;
    bool compareGeometry = false, compareLights = false, animate = false, overlap = false;
    RendererOptions renderer;
    Options(int argc, char** argv) {
        const auto usage =
            "Usage: render_bench "
            "sponza|bistro|interior|helmet|boombox|spheres|normals|mirror|uv|FILE [--view 1] "
            "[--size 1280x720] [--benchmark] [--profile-shadows|--profile-graph] [--preview "
            "NEW.png] [--geometry auto|legacy|reference|gpu|hiz|predict] [--aa "
            "off|spatial|temporal] [--no-aa] [--scale 0.5..1] "
            "[--taa-view color|motion|rejection|weight] [--motion-study NEW_DIR] "
            "[--no-indexed-textures] [--no-shadows] [--no-shadow-culling] [--no-validation] "
            "[--frames-in-flight 1|2] "
            "[--studio] [--lights N] [--light-mode auto|clustered|all|single] [--animate-lights] "
            "[--overlap] [--compare-lights] [--compare-geometry]";
        if (argc < 2) throw std::invalid_argument(usage);
        scene = argv[1];
        for (int i = 2; i < argc; ++i) {
            const std::string_view flag = argv[i];
            if (aa.parse(flag, i, argc, argv)) continue;
            if (flag == "--benchmark")
                benchmark = true;
            else if (flag == "--profile-shadows")
                benchmark = profileShadows = true;
            else if (flag == "--profile-graph")
                benchmark = profileGraph = true;
            else if (flag == "--compare-geometry")
                compareGeometry = true;
            else if (flag == "--compare-lights")
                compareLights = true;
            else if (flag == "--animate-lights")
                animate = true;
            else if (flag == "--overlap")
                overlap = true;
            else if (flag == "--studio")
                studio = true;
            else if (flag == "--no-indexed-textures")
                renderer.indexed_textures = false;
            else if (flag == "--no-validation")
                renderer.validation = false;
            else if (flag == "--no-shadow-culling")
                cullShadows = false;
            else if (flag == "--no-shadows")
                shadows = false;
            else if (++i == argc)
                throw std::invalid_argument(usage);
            else if (flag == "--motion-study") {
                study = argv[i];
                if (study.empty()) throw std::invalid_argument("Expected a study directory");
            } else if (flag == "--lights") {
                lights = positive(argv[i]);
                if (lights > 1'000'000)
                    throw std::invalid_argument(
                        "Benchmark supports up to one million generated lights");
            } else if (flag == "--light-mode") {
                const std::string_view value = argv[i];
                if (value == "single")
                    mode = LightMode::single_pass;
                else if (value == "all")
                    mode = LightMode::all;
                else if (value == "clustered")
                    mode = LightMode::clustered;
                else if (value == "auto")
                    mode = LightMode::automatic;
                else
                    throw std::invalid_argument(
                        "Expected --light-mode auto, clustered, all or single");
            } else if (flag == "--frames-in-flight") {
                renderer.frames_in_flight = positive(argv[i]);
                if (renderer.frames_in_flight > 2)
                    throw std::invalid_argument("--frames-in-flight must be 1 or 2");
            } else if (flag == "--preview") {
                preview = argv[i];
                if (fs::path(preview).extension() != ".png" || fs::exists(preview))
                    throw std::invalid_argument("Choose a new .png file for --preview");
            } else if (flag == "--view")
                view = positive(argv[i]) - 1;
            else if (flag == "--size") {
                std::string_view size = argv[i];
                const auto sep        = size.find('x');
                if (sep == size.npos) throw std::invalid_argument(usage);
                width  = positive(size.substr(0, sep));
                height = positive(size.substr(sep + 1));
                if (width > 8192 || height > 8192)
                    throw std::invalid_argument("Maximum size is 8192x8192");
            } else
                throw std::invalid_argument(usage);
        }
        if (compareGeometry && (compareLights || aa.geometry == GeometryMode::reference))
            throw std::invalid_argument("Use --compare-geometry with one candidate geometry mode");
        if (mode == LightMode::single_pass && aa.geometry >= GeometryMode::hiz)
            throw std::invalid_argument("Depth-pyramid geometry requires a depth prepass");
        if (!study.empty() && (benchmark || !preview.empty() || compareGeometry || compareLights ||
                               fs::exists(study)))
            throw std::invalid_argument(
                "Choose a new --motion-study directory and run separately from timing, light "
                "comparisons and previews");
        aa.select(!benchmark && !compareGeometry && !compareLights && preview.empty());
        if ((animate || overlap) && !lights)
            throw std::invalid_argument("--animate-lights and --overlap require --lights N");
        if (profileGraph && profileShadows)
            throw std::invalid_argument("Choose one profiling detail level");
    }
    fs::path model() const {
        const fs::path base = "build/benchmarks";
        if (scene == "sponza" || scene == "bistro" || scene == "interior")
            return base / "cooked" / (scene + ".emodel");
        const char* sample = scene == "helmet"    ? "FlightHelmet"
                             : scene == "boombox" ? "BoomBox"
                             : scene == "spheres" ? "MetalRoughSpheres"
                             : scene == "normals" ? "NormalTangentTest"
                             : scene == "mirror"  ? "NormalTangentMirrorTest"
                             : scene == "uv"      ? "TextureCoordinateTest"
                                                  : nullptr;
        if (sample) return base / "Khronos" / sample / "glTF" / (std::string(sample) + ".gltf");
        return scene;
    }
};

float fit(ModelInfo& info, float aspect, bool spheres) {
    const auto half    = (info.max + info.min * -1.f) * .5f;
    const float radius = std::max(.001f, std::sqrt(dot(half, half)));
    if (info.views.empty()) {
        Camera eye;
        // Frame the projected bounds. A bounding sphere wastes much of the
        // viewport on the flat normal-map and UV test charts.
        const float distance =
            half.z +
            std::max(radius * .05f, 1.12f * eye.focal_length * std::max(half.y, half.x / aspect));
        eye.position = (info.max + info.min) * .5f + Vec3{0, 0, distance};
        eye.nearest  = radius * .01f;
        eye.farthest = distance + radius * 20;
        if (spheres) {
            // The two labeled grids are back-to-back. Stop halfway between
            // them for each inspection view. The third view shows both.
            auto front     = eye;
            front.farthest = distance;
            auto back      = front;
            back.position.z -= 2 * distance;
            back.yaw = std::acos(-1.f);
            info.views.push_back({"Silver grid", front});
            info.views.push_back({"Gold grid", back});
        }
        info.views.push_back({"Bounds", eye});
    } else {
        // The Bistro FBX cameras start at 1 mm. Give 32-bit forward depth
        // enough precision for distant railings and decals.
        for (auto& v : info.views) {
            v.camera.nearest =
                std::max(v.camera.nearest, std::min(.05f, v.camera.farthest * .001f));
        }
    }
    return radius;
}

void report(std::vector<double>& times, std::string_view label = "GPU") {
    std::sort(times.begin(), times.end());
    auto at = [&](unsigned p) { return times[(times.size() * p + 99) / 100 - 1]; };
    std::cout << std::fixed << std::setprecision(3) << label << " ms (" << times.size()
              << " frames after " << warmup << " warmup)   p50 " << at(50) << "   p95 " << at(95)
              << "   p99 " << at(99) << "   max " << times.back() << "\n";
}
// A fixed view must submit the same work on every measured frame.
struct ShadowSamples {
    profile::ShadowStats first;
    std::array<std::vector<double>, profile::ShadowStats::capacity> tiles;
    std::vector<double> total;
    void add(const profile::Frame& frame, uint32_t passes) {
        if (!frame.previous_shadows || frame.previous_shadows->count != passes)
            throw std::runtime_error("Missing or unexpected shadow passes");
        if (!passes) return;
        const auto& stats = *frame.previous_shadows;
        if (!stats.gpu_ms) throw std::runtime_error("Missing shadow timestamps");
        if (total.empty()) first = stats;
        total.push_back(*stats.gpu_ms);
        for (uint32_t i = 0; i < passes; ++i) {
            const auto& tile = stats.cascades[i];
            const auto& base = first.cascades[i];
            if (!tile.gpu_ms || tile.draws != base.draws || tile.triangles != base.triangles ||
                tile.masked_draws != base.masked_draws ||
                tile.masked_triangles != base.masked_triangles)
                throw std::runtime_error("Missing cascade timing or changing shadow workload");
            tiles[i].push_back(*tile.gpu_ms);
        }
    }
    void print() {
        if (total.empty()) {
            std::cout << "No shadow draws scheduled\n";
            return;
        }
        for (uint32_t i = 0; i < first.count; ++i) {
            const auto& tile = first.cascades[i];
            const auto label = "Cascade " + std::to_string(i + 1);
            std::cout << label << "   " << tile.draws << " draws   " << tile.triangles
                      << " triangles   including " << tile.masked_draws << " masked draws   "
                      << tile.masked_triangles << " masked triangles\n";
            report(tiles[i], label);
        }
        report(total, "Shadow tiles");
    }
};
struct GraphSamples {
    struct Timings {
        std::string name;
        std::vector<double> cpu, gpu;
    };
    std::vector<Timings> passes;
    std::vector<double> before;

    void add(const profile::Frame& frame) {
        if (!frame.previous_before_graph_ms)
            throw std::runtime_error("Missing initial GPU interval");
        before.push_back(*frame.previous_before_graph_ms);
        if (passes.empty())
            for (const auto& p : frame.previous_passes)
                passes.push_back({p.name});
        if (passes.empty() || passes.size() != frame.previous_passes.size())
            throw std::runtime_error("Missing or changing render graph");
        for (size_t i = 0; i < passes.size(); ++i) {
            const auto& p = frame.previous_passes[i];
            if (!p.gpu_ms || passes[i].name != p.name)
                throw std::runtime_error("Missing or unexpected pass timing");
            passes[i].cpu.push_back(p.record_ms);
            passes[i].gpu.push_back(*p.gpu_ms);
        }
    }

    void print(const graph::Inspection& reportData) {
        const auto& plan = reportData.plan;
        if (plan.steps.size() != passes.size()) throw std::runtime_error("Unexpected final graph");
        std::cout << "Render graph at submission " << reportData.submission << "   "
                  << plan.steps.size() << " passes   " << plan.transients.size()
                  << " transient images per slot\n";
        report(before, "  GPU before first pass");
        for (size_t i = 0; i < passes.size(); ++i) {
            const auto& step = plan.steps[i];
            auto& timing     = passes[i];
            if (timing.name != step.name || timing.cpu.size() != samples)
                throw std::runtime_error("Incomplete graph sample");
            std::cout << "  [" << i << "] " << step.name << "   " << step.barriers.size()
                      << " barriers\n";
            report(timing.gpu, "    GPU " + step.name);
            report(timing.cpu, "    CPU " + step.name);
        }
        for (const auto& name : plan.removed)
            std::cout << "  Culled " << name << "\n";
        for (size_t i = 0; i < plan.resources.size(); ++i) {
            const auto& r = plan.resources[i];
            if (r.first == graph::unused) continue;
            const auto [fmt, width, height] = r.description;
            std::cout << "  " << r.name << "   ";
            switch (r.lifetime) {
                case graph::Lifetime::transient: std::cout << "transient #" << r.physical; break;
                case graph::Lifetime::history: std::cout << "history"; break;
                case graph::Lifetime::persistent: std::cout << "persistent"; break;
                case graph::Lifetime::external: std::cout << "external"; break;
            }
            if (fmt != graph::Format::buffer) std::cout << " " << width << "x" << height;
            std::cout << "   passes " << r.first << "-" << r.last << "   "
                      << reportData.allocation_bytes[i] << " bytes\n";
        }
        std::cout << "Graph attachments (bytes)   active slot " << reportData.active_transient_bytes
                  << "   pooled all slots " << reportData.pooled_bytes << "   history "
                  << reportData.history_bytes << "   combined peak " << reportData.peak_bytes
                  << "\n";
    }
};
// Fixed input frames, independent of GPU speed. The same path can be
// captured with any AA mode and diagnostic view for direct comparison.
void motionStudy(Engine& app, const Options& options, const Camera& start,
                 std::span<const Draw> draws, Lighting light, float radius) {
    if (!fs::create_directories(options.study))
        throw std::runtime_error("Cannot create study directory");
    const float pixel = 2.f / (start.focal_length * options.height);
    bench::LightRig rig;
    Input input;
    for (unsigned i = 0; i <= 108; ++i) {
        if (!app.poll(input) || input.pressed(Key::Escape))
            throw std::runtime_error("Study interrupted");
        Camera eye = start;
        if (i >= 32 && i < 92) {
            // Quarter-pixel steps at the center, then 12 fast turns.
            eye.yaw += .25f * pixel * std::min(i - 31, 48u);
            if (i >= 80) eye.yaw += .04f * (i - 79);
        }
        if (i == 92) app.reset_history();
        if (i == 0 || options.animate)
            rig.update(light, start, float(options.width) / options.height, radius, options.lights,
                       options.overlap, options.animate ? i / 60.f : 0.f);
        const bool save = i == 15 || i == 16 || i == 23 || i == 24 || (i >= 37 && i <= 40) ||
                          i == 48 || i == 64 || i == 79 || i == 80 || i == 91 || i == 92 ||
                          i == 93 || i == 100 || i == 108;
        const auto file = (options.study / ("frame-" + std::to_string(i) + ".png")).string();
        TemporalImage data;
        auto* readback = save && light.temporal_aa ? &data : nullptr;
        if (!app.render(eye, draws, {}, light, save ? file.c_str() : nullptr, {}, nullptr,
                        readback) ||
            app.stats().submitted != i + 1)
            throw std::runtime_error("Missing study frame, keep the window visible");
        if (save) std::cout << "Saved " << file;
        if (readback) {
            size_t rejected = 0;
            double speed    = 0;
            for (size_t j = 3; j < data.result.rgba.size(); j += 4)
                rejected += data.result.rgba[j] < 0;
            for (size_t j = 0; j < data.motion.rgba.size(); j += 4)
                speed += std::hypot(data.motion.rgba[j], data.motion.rgba[j + 1]);
            std::cout << "   rejected " << 400. * rejected / data.result.rgba.size()
                      << "%   mean motion " << 4. * speed / data.motion.rgba.size() << " px";
        }
        if (save) std::cout << "\n";
    }
}
}  // namespace

int main(int argc, char** argv) try {
    const Options options(argc, argv);
    const auto file = options.model().string();
    if (!fs::is_regular_file(file))
        throw std::runtime_error("Missing " + file +
                                 ". See docs/RENDER_BENCHMARKS.md for asset setup.");
    Engine app;
    const auto title     = "Render benchmark - " + options.scene;
    const char* panorama = nullptr;
    if (!options.studio && options.scene == "bistro")
        panorama = "build/benchmarks/ORCA/Bistro_v5_2/san_giuseppe_bridge_4k.hdr";
    if (!options.studio && options.scene == "sponza")
        panorama = "build/benchmarks/Intel/main_sponza/textures/kloppenheim_05_4k.hdr";
    if (!app.open(options.width, options.height, title.c_str(), {}, nullptr, panorama,
                  options.renderer))
        return 1;
    std::cout << "Vulkan validation "
              << (options.renderer.validation ? "requested" : "not requested")
              << "   frames in flight " << app.stats().frames_in_flight << "   geometry "
              << options.aa.geometryName() << "   multi-draw " << app.stats().gpu_geometry
              << "   indexed textures " << app.stats().indexed_textures
              << "   renderer before scene " << app.stats().device_memory.bytes << " bytes\n";
    const auto detail = options.profileGraph     ? profile::Detail::graph
                        : options.profileShadows ? profile::Detail::shadows
                                                 : profile::Detail::frame;
    if (options.benchmark && !app.enable_profiling(detail))
        throw std::runtime_error("Profiling unavailable");
    ModelInfo info;
    const auto start  = Clock::now();
    const auto draws  = app.load_model(file.c_str(), &info);
    const auto loaded = Clock::now();
    if (draws.empty()) throw std::runtime_error(app.asset_error());
    const float radius =
        fit(info, float(options.width) / options.height, options.scene == "spheres");
    Lighting light;
    light.shadows             = options.shadows;
    light.cull_shadow_casters = options.cullShadows;
    auto aa                   = options.aa;
    aa.apply(light);
    light.shadow_extent    = std::max(.1f, radius);
    light.cascaded_shadows = radius > 12;
    if (!light.cascaded_shadows) light.shadow_center = (info.max + info.min) * .5f;
    if (options.scene == "sponza") {
        light.sun_direction = {-.35f, 1.f, .38f};
        light.shadow_extent = 20;
    }
    if (options.scene == "bistro") light.shadow_extent = 72;
    if (options.scene == "interior") light.shadow_extent = 25;
    // Preserve source colors, positions and relative intensities. The engine's
    // tonemapper operates in scene units, so calibrate lux and candela per view.
    if (!options.studio && options.scene == "bistro") {
        if (info.directionals.size() != 1) throw std::runtime_error("Expected the ORCA sun");
        const auto& sun     = info.directionals.front();
        light.sun_direction = sun.direction;
        light.sun_id        = sun.light_id;
        light.sun_radiance  = sun.radiance * (1.f / 16000);
        light.environment   = .68f;
    }
    if (!options.studio && options.scene == "interior") {
        if (info.points.size() != 4) throw std::runtime_error("Expected four ORCA point lights");
        light.sun_radiance = {};
        light.shadows      = false;
        light.environment  = .22f;
        for (auto& point : info.points)
            point.intensity = point.intensity * (1.f / 2200);
        light.points = info.points;
    }
    if (!options.studio && file == options.scene) {
        light.points = info.points;
        light.spots  = info.spots;
    }
    light.light_mode = options.mode;
    bench::LightRig rig;
    std::cout << "Environment " << (panorama ? panorama : "analytic") << "   point lights "
              << (options.lights ? options.lights - options.lights / 4 : light.points.size())
              << "   spot lights " << (options.lights ? options.lights / 4 : light.spots.size())
              << "   lighting "
              << (options.mode == LightMode::single_pass ? "single"
                  : options.mode == LightMode::clustered ? "clustered"
                  : options.mode == LightMode::all       ? "all"
                                                         : "auto")
              << (options.animate ? "   moving" : "") << (options.overlap ? "   overlapping" : "")
              << "\n";
    if (options.view >= info.views.size())
        throw std::invalid_argument("View out of range, scene has " +
                                    std::to_string(info.views.size()));
    size_t view = options.view;
    Camera eye;
    auto reset = [&] {
        app.reset_history();
        eye = info.views[view].camera;
        std::cout << "View " << view + 1 << "/" << info.views.size() << "   "
                  << info.views[view].name << "   eye " << eye.position.x << " " << eye.position.y
                  << " " << eye.position.z << "   yaw " << eye.yaw << " pitch " << eye.pitch
                  << "\n";
    };
    reset();
    std::cout << draws.size() << " draws   " << info.triangles << " triangles   "
              << app.stats().assets.texture_sets << " texture sets   "
              << std::chrono::duration_cast<std::chrono::milliseconds>(loaded - start).count()
              << " ms CPU load\n";
    if (!options.study.empty()) {
        motionStudy(app, options, eye, draws, light, radius);
        return 0;
    }
    const bool interactive = !options.benchmark && !options.compareLights &&
                             !options.compareGeometry && options.preview.empty();
    if (interactive)
        std::cout << "Right drag to look, WASD to move, Q/E down/up, Shift for speed, C for next "
                     "camera, R to reset, L for clustered or all lights, T for AA, V for temporal "
                     "views, Esc to quit\n";
    FlyCamera fly;
    fly.speed              = std::clamp(radius * .4f, .01f, 4.f);
    fly.fast_speed         = fly.speed * 4;
    fly.normalize_diagonal = true;
    Input input;
    unsigned frame = 0;
    size_t rigView = info.views.size();
    std::vector<double> times, preparation, records, intervals, waits, acquires, latency, presents;
    profile::GeometryStats geometryStats;
    std::vector<double> submits, submission;
    ShadowSamples shadowSamples;
    GraphSamples graphSamples;
    bench::ClusterSamples clusterSamples;
    uint64_t completed  = 0;
    unsigned overlapped = 0;
    auto measure        = [&](const profile::Frame& result) {
        if (!result.completed_submission) return;
        if (result.completed_submission != ++completed || !result.previous_gpu_ms)
            throw std::runtime_error("Missing or out-of-order GPU timing");
        if (completed == 1)
            std::cout << "First GPU frame including upload " << *result.previous_gpu_ms << " ms\n";
        if (completed == 1 && result.previous_upload_gpu_ms)
            std::cout << "Upload batch " << result.previous_upload_bytes << " bytes   GPU ms "
                      << *result.previous_upload_gpu_ms << "\n";
        if (completed <= warmup) return;
        times.push_back(*result.previous_gpu_ms);
        if (result.previous_geometry) geometryStats = *result.previous_geometry;
        if (options.profileShadows) shadowSamples.add(result, light.shadow_passes());
        if (options.profileGraph) graphSamples.add(result);
        if (result.previous_clusters) clusterSamples.add(*result.previous_clusters);
    };
    auto lastRendered    = Clock::now();
    auto last            = Clock::now();
    uint64_t uploadBytes = 0;
    while (app.poll(input) && !input.pressed(Key::Escape)) {
        const auto now = Clock::now();
        if (interactive) {
            if (input.pressed(Key::C)) {
                view = (view + 1) % info.views.size();
                reset();
            }
            if (input.pressed(Key::R)) reset();
            if (input.pressed(Key::T)) aa.toggle();
            if (input.pressed(Key::V)) aa.cycleView();
            aa.apply(light);
            if (input.pressed(Key::L)) {
                light.light_mode =
                    light.light_mode == LightMode::all ? LightMode::clustered : LightMode::all;
                std::cout << "Lighting "
                          << (light.light_mode == LightMode::all ? "all" : "clustered") << "\n";
            }
            const auto mouse = input.drag(MouseButton::Right);
            fly.move(
                eye,
                {AxisBinding{Key::W, Key::S}.read(input), AxisBinding{Key::D, Key::A}.read(input),
                 AxisBinding{Key::E, Key::Q}.read(input), mouse.x, mouse.y, input.held(Key::Shift)},
                std::min(.1f, std::chrono::duration<float>(now - last).count()));
        }
        last              = now;
        const float phase = !options.animate ? 0.f
                            : interactive    ? std::chrono::duration<float>(now - loaded).count()
                                             : frame * (1.f / 60.f);
        // Keep synthetic scene generation outside fixed-view timing samples.
        if (options.animate || rigView != view) {
            rig.update(light, info.views[view].camera, float(options.width) / options.height,
                       radius, options.lights, options.overlap, phase);
            rigView = view;
        }
        if (options.compareGeometry && !options.benchmark && options.preview.empty()) {
            bench::compareGeometry(app, eye, draws, light);
            return 0;
        }
        if (options.compareLights && !options.benchmark && options.preview.empty()) {
            bench::compare(app, eye, draws, light);
            return 0;
        }
        const bool capture =
            !options.preview.empty() && frame == (options.benchmark ? warmup + samples
                                                  : aa.temporal()   ? 16u
                                                                    : 2u);
        if (!app.render(eye, draws, {}, light, capture ? options.preview.c_str() : nullptr))
            return 1;
        const auto rendered = Clock::now();
        const auto stats    = app.stats();
        if (!frame) {
            uploadBytes = stats.uploads.bytes;
            std::cout << stats.width << "x" << stats.height << "   AA " << aa.name() << "   scale "
                      << aa.scale << "   shadow passes " << light.shadow_passes()
                      << "   shadow culling " << (light.cull_shadow_casters ? "on" : "off") << "   "
                      << stats.assets.images << " images   " << stats.textures.bytes / (1024 * 1024)
                      << " MiB texture allocations   " << stats.uploads.bytes / (1024 * 1024)
                      << " MiB uploaded in " << stats.uploads.batches << " batch(es)\n"
                      << "First frame wall ms "
                      << std::chrono::duration<double, std::milli>(Clock::now() - now).count();
            if (options.benchmark)
                std::cout << "   upload record " << stats.frame.upload_record_ms << "   record "
                          << stats.frame.record_ms << "   submit " << stats.frame.submit_ms
                          << "   present " << stats.frame.present_ms;
            std::cout << "\n" << std::flush;
        }
        if (capture) {
            std::cout << "Saved " << options.preview << "\n";
            if (options.compareGeometry) bench::compareGeometry(app, eye, draws, light);
            if (options.compareLights) bench::compare(app, eye, draws, light);
        }
        if (options.benchmark) {
            if (stats.submitted != uint64_t(frame) + 1)
                throw std::runtime_error("Skipped benchmark frame, keep the window visible");
            if (stats.width != unsigned(options.width) || stats.height != unsigned(options.height))
                throw std::runtime_error("Drawable differs from requested benchmark size");
            if (stats.uploads.bytes != uploadBytes)
                throw std::runtime_error("Unexpected asset uploads during benchmark");
            if (capture) return 0;
            measure(stats.frame);
            if (frame >= warmup) {
                if (!stats.frame.poll_to_present_ms)
                    throw std::runtime_error("Missing input poll timestamp");
                overlapped += stats.frame.outstanding_at_prepare != 0;
                preparation.push_back(stats.frame.instances_ms);
                records.push_back(stats.frame.record_ms);
                submits.push_back(stats.frame.submit_ms);
                submission.push_back(stats.frame.instances_ms + stats.frame.record_ms +
                                     stats.frame.submit_ms);
                intervals.push_back(
                    std::chrono::duration<double, std::milli>(rendered - lastRendered).count());
                waits.push_back(stats.frame.fence_ms);
                acquires.push_back(stats.frame.acquire_ms);
                latency.push_back(*stats.frame.poll_to_present_ms);
                presents.push_back(stats.frame.present_ms);
            }
            lastRendered = rendered;
            if (frame + 1 == warmup + samples) {
                std::vector<profile::Frame> remaining;
                if (!app.drain_profiles(remaining)) throw std::runtime_error("Timing drain failed");
                for (const auto& result : remaining)
                    measure(result);
                if (times.size() != samples || records.size() != samples)
                    throw std::runtime_error("Incomplete benchmark");
                if (options.profileShadows) shadowSamples.print();
                if (options.profileGraph) graphSamples.print(app.inspect_graph());
                bench::printGeometry(geometryStats);
                clusterSamples.print(samples);
                std::cout << "Prior submission pending at preparation " << overlapped << "/"
                          << samples << "\n";
                report(preparation, "CPU preparation");
                report(records, "CPU record");
                report(submits, "Queue submit");
                report(submission, "CPU preparation + record + submit");
                report(times);
                report(intervals, "Frame interval");
                report(waits, "Slot wait");
                report(acquires, "Acquire");
                report(presents, "Present");
                report(latency, "Poll to present return");
                std::cout << "Renderer allocations " << stats.device_memory.bytes
                          << " bytes live   " << stats.device_memory.peak_bytes
                          << " bytes peak   frames over 33 ms "
                          << std::count_if(intervals.begin(), intervals.end(),
                                           [](double t) { return t > 33; })
                          << "\n";
                if (options.preview.empty()) {
                    if (options.compareGeometry) bench::compareGeometry(app, eye, draws, light);
                    if (options.compareLights) bench::compare(app, eye, draws, light);
                    return 0;
                }
            }
        } else if (capture)
            return 0;
        ++frame;
    }
    return interactive ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << "render_bench: " << e.what() << "\n";
    return 1;
}
