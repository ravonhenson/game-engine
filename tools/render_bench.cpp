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
#include "bench_scene.h"
#include "engine/engine.h"
#include "local_shadow_options.h"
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
    bool stability = false, reference = false;
    render_tools::RenderOptions aa;
    render_tools::ShadowOptions local;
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
            "[--taa-view color|motion|rejection|weight] [--motion-study NEW_DIR | "
            "--stability-study NEW_DIR|- | --stability-reference NEW_DIR] "
            "[--no-indexed-textures] [--no-shadows] [--no-shadow-culling] [--no-validation] "
            "[--frames-in-flight 1|2] "
            "[--studio] [--lights N] [--light-mode auto|clustered|all|single] [--animate-lights] "
            "[--local-shadows off|hard|pcf|soft] [--source-radius M] [--shadow-tile 128|256|512] "
            "[--shadow-samples 4..64] [--shadow-updates 1..4] [--shadow-bias TEXELS] "
            "[--overlap] [--compare-lights] [--compare-geometry]";
        if (argc < 2) throw std::invalid_argument(usage);
        scene = argv[1];
        for (int i = 2; i < argc; ++i) {
            const std::string_view flag = argv[i];
            if (aa.parse(flag, i, argc, argv) || local.parse(flag, i, argc, argv)) continue;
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
            else if (flag == "--motion-study" || flag == "--stability-study" ||
                     flag == "--stability-reference") {
                if (!study.empty()) throw std::invalid_argument("Choose one camera study");
                reference = flag == "--stability-reference";
                stability = reference || flag == "--stability-study";
                study     = argv[i];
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
                               (!(stability && study == "-") && fs::exists(study))))
            throw std::invalid_argument(
                "Choose a new study directory and run separately from timing, light "
                "comparisons and previews");
        aa.select(!benchmark && !compareGeometry && !compareLights && preview.empty());
        if (reference && (study == "-" || !aa.temporal() || aa.view != TemporalView::color ||
                          aa.scale != 1 || animate))
            throw std::invalid_argument(
                "A stability reference needs a new directory, a fixed scene, temporal AA, "
                "native scale and the color view");
        if ((animate || overlap) && !lights)
            throw std::invalid_argument("--animate-lights and --overlap require --lights N");
        if (profileGraph && profileShadows)
            throw std::invalid_argument("Choose one profiling detail level");
    }
};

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
FlyCamera controls(float radius) {
    FlyCamera fly;
    fly.speed              = std::clamp(radius * .4f, .01f, 4.f);
    fly.fast_speed         = fly.speed * 4;
    fly.normalize_diagonal = true;
    return fly;
}

// A single render at each subpixel center. Fail if a resize or a missed
// submission restarted the grid, even if the final frame was captured.
void referencePose(Engine& app, Input& input, const Camera& eye, std::span<const Draw> draws,
                   Lighting light, const fs::path& file) {
    constexpr auto grid = temporal_reference_grid;
    light.temporal_view = TemporalView::reference;
    app.reset_history();
    auto submitted  = app.stats().submitted;
    const auto name = file.string();
    for (uint32_t j = 0; j < grid * grid; ++j) {
        if (j && (!app.poll(input) || input.pressed(Key::Escape)))
            throw std::runtime_error("Reference interrupted");
        const bool last = j + 1 == grid * grid;
        if (!app.render(eye, draws, {}, light, last ? name.c_str() : nullptr) ||
            app.stats().submitted != ++submitted)
            throw std::runtime_error("Missed a reference frame");
    }
    const auto graph       = app.inspect_graph();
    const float lastOffset = .5f - .5f / grid;
    if (!graph.previous_temporal || graph.jitter_x != lastOffset || graph.jitter_y != lastOffset)
        throw std::runtime_error("Incomplete reference grid");
    std::cout << "Saved " << name << "\n";
}

// Fixed input frames, independent of GPU speed. The same path can be
// captured with any AA mode and diagnostic view for direct comparison.
void motionStudy(Engine& app, const Options& options, const Camera& start,
                 std::span<const Draw> draws, Lighting light, float radius) {
    const bool reportOnly = options.stability && options.study == "-";
    if (reportOnly && !light.temporal_aa)
        throw std::invalid_argument("The stability report requires temporal AA");
    if (!reportOnly && !fs::create_directories(options.study))
        throw std::runtime_error("Cannot create study directory");
    const float pixel = 2.f / (start.focal_length * options.height);
    bench::LightRig rig;
    Input input;
    // Both stability paths start at the same pose and sample every
    // jitter phase. The second uses the interactive mouse and D bindings.
    constexpr unsigned warm = 48, turn = warm + 16, walk = turn + 12, stop = walk + 12,
                       settled = stop + 24, span = settled + 8;
    const auto fly = controls(radius);
    // Keep the original 4 mm step on large scenes. Small controls such as
    // the 2 cm BoomBox need the same scale adjustment as the fly camera.
    const float fineStep = fly.speed * .001f;
    if (options.stability)
        std::cout << "Fine step " << fineStep << "   fly speed " << fly.speed
                  << "   radians per count " << fly.sensitivity << "\n";
    Camera eye = start;
    std::vector<float> previous;
    TemporalImage data;
    unsigned fixedChanges = 0, movingChanges = 0;
    const unsigned frames = options.stability ? 2 * span : 109;
    for (unsigned n = 0; n < frames; ++n) {
        if (!app.poll(input) || input.pressed(Key::Escape))
            throw std::runtime_error("Study interrupted");
        const bool interactive = n >= span;
        const unsigned i       = n % span;
        if (!interactive || i == 0) eye = start;
        if (interactive) {
            if (!i) app.reset_history();
            CameraMotion motion{};
            if (i >= turn && i < walk) motion.look_x = 1;
            if (i >= walk && i < stop) motion.right = 1;
            fly.move(eye, motion, 1.f / 60);
        } else if (options.stability) {
            eye.yaw += .25f * pixel * (std::clamp(i, turn - 1, walk - 1) - (turn - 1));
            eye.position.z += fineStep * (std::clamp(i, walk - 1, stop - 1) - (walk - 1));
        } else {
            if (i >= 32 && i < 92) {
                // Quarter-pixel steps at the center, then 12 fast turns.
                eye.yaw += .25f * pixel * std::min(i - 31, 48u);
                if (i >= 80) eye.yaw += .04f * (i - 79);
            }
            if (i == 92) app.reset_history();
        }
        if (i == 0 || options.animate)
            rig.update(light, start, float(options.width) / options.height, radius, options.lights,
                       options.overlap, options.animate ? i / 60.f : 0.f);
        options.local.sizeSources(rig);
        const auto prefix = interactive ? "controls-" : "frame-";
        if (options.reference) {
            // One pose for each endpoint plus every step of the turn
            // and strafe. The final moving pose is also the settled one.
            if (i == warm || (i >= turn && i < stop)) {
                const unsigned index = i == warm ? 0 : i - turn + 1;
                referencePose(app, input, eye, draws, light,
                              options.study / (prefix + std::to_string(index) + ".png"));
            }
            continue;
        }
        const bool check  = options.stability && ((i >= warm && i < stop) || i >= settled);
        const bool sample = i == 15 || i == 16 || i == 23 || i == 24 || (i >= 37 && i <= 40) ||
                            i == 48 || i == 64 || i == 79 || i == 80 || i == 91 || i == 92 ||
                            i == 93 || i == 100 || i == 108;
        const bool save = options.stability ? (i >= warm && !reportOnly) : sample;
        std::string file;
        if (save) {
            const auto index = options.stability ? i - warm : i;
            file             = (options.study / (prefix + std::to_string(index) + ".png")).string();
        }
        auto* readback = (save || check) && light.temporal_aa ? &data : nullptr;
        if (!app.render(eye, draws, {}, light, save ? file.c_str() : nullptr, {}, nullptr,
                        readback) ||
            app.stats().submitted != n + 1)
            throw std::runtime_error("Missing study frame, keep the window visible");
        if (save) std::cout << "Saved " << file;
        if (readback && save) {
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
        if (readback && check) {
            const auto& pixels = data.result.rgba;
            if (pixels.empty() || (!previous.empty() && pixels.size() != previous.size()))
                throw std::runtime_error("Stability study needs a fixed output size");
            if (i != warm && i != settled) {
                for (size_t j = 0; j < pixels.size(); ++j) {
                    if (j % 4 == 3 || pixels[j] == previous[j]) continue;
                    if (i >= turn && i < stop)
                        ++movingChanges;
                    else
                        ++fixedChanges;
                    break;
                }
            }
            previous.swap(data.result.rgba);
        }
    }
    if (options.reference)
        std::cout << "Reference complete, 50 poses at "
                  << temporal_reference_grid * temporal_reference_grid << " samples per pixel\n";
    else if (options.stability && light.temporal_aa)
        std::cout << "Resolved RGB changed on " << fixedChanges << "/44 fixed transitions and "
                  << movingChanges << "/48 moving transitions\n";
}
}  // namespace

int main(int argc, char** argv) try {
    const Options options(argc, argv);
    const auto file = bench::modelPath(options.scene).string();
    if (!fs::is_regular_file(file))
        throw std::runtime_error("Missing " + file +
                                 ". See docs/RENDER_BENCHMARKS.md for asset setup.");
    Engine app;
    const auto title     = "Render benchmark - " + options.scene;
    const char* panorama = bench::panoramaPath(options.scene, options.studio);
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
        bench::fit(info, float(options.width) / options.height, options.scene == "spheres");
    Lighting light;
    light.shadows             = options.shadows;
    light.cull_shadow_casters = options.cullShadows;
    auto aa                   = options.aa;
    aa.apply(light);
    bench::lightScene(light, info, radius, options.scene, options.studio);
    light.light_mode    = options.mode;
    light.local_shadows = options.local.settings;
    options.local.sizeSources(info);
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
                     "camera, R to reset, L for clustered or all lights, H for local shadows, "
                     "T for AA, V for temporal "
                     "views, Esc to quit\n";
    const auto fly = controls(radius);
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
    bool filling         = false;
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
            if (input.pressed(Key::H)) {
                using Filter = LocalShadowFilter;
                auto& choice = light.local_shadows.filter;
                choice       = Filter((unsigned(choice) + 1) % 4);
                std::cout << "Local shadows "
                          << render_tools::ShadowOptions::filters[unsigned(choice)] << "\n";
            }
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
            options.local.sizeSources(rig);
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
        // Do not freeze a partially-filled atlas into a static preview.
        const bool capture = !options.preview.empty() &&
                             (options.benchmark ? frame == warmup + samples
                                                : frame >= (aa.temporal() ? 16u : 2u) && !filling);
        if (!app.render(eye, draws, {}, light, capture ? options.preview.c_str() : nullptr))
            return 1;
        const auto rendered = Clock::now();
        const auto stats    = app.stats();
        filling = stats.local_shadows.deferred && stats.local_shadows.updated && !options.animate;
        if (options.local.enabled() && (frame == 0 || frame == warmup + samples - 1 || capture)) {
            const auto& ls = stats.local_shadows;
            std::cout << "Local shadows " << options.local.name() << "   " << ls.requested
                      << " requested   " << ls.updated << " updated   " << ls.reused << " reused   "
                      << ls.deferred << " deferred   " << ls.faces << " faces   " << ls.atlas_bytes
                      << " bytes\n";
        }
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
