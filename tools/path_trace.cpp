// Fixed-view offline reference renderer. Vulkan comparisons open a temporary window.
#include <bit>
#include <charconv>
#include <chrono>
#include <optional>
#include <sstream>
#include <string_view>

#include "assets/cooked.h"
#ifdef PATH_ASSET_IO
#include "assets/cook.h"
#endif
#include "bench_scene.h"
#include "local_shadow_options.h"
#include "path_compare.h"
#include "path_output.h"
#include "path_scenes.h"
#ifdef PATH_VULKAN
#include "probe_compare.h"
#include "probe_motion.h"
#include "probe_ray_compare.h"
#include "probe_update_compare.h"
#endif

namespace {
using namespace engine;
using namespace engine::trace;
using namespace reference;
using Clock = std::chrono::steady_clock;
double seconds(Clock::time_point t) {
    return std::chrono::duration<double>(Clock::now() - t).count();
}
constexpr auto usage =
    "Usage: path_trace room|bounce|bistro|sponza|interior|helmet|FILE "
    "[--size 320x180] [--view 1] [--samples 64] [--bounces 4] [--batch 16] [--seed 1] "
    "[--threads N] [--grid 1|2|4|8] [--exposure 1] [--studio] [--compare] [--no-validation] "
    "[--probes] [--probe-passes 1] [--probe-resolution 10] [--probe-frames N] [--checkpoints] "
    "[--probe-motion] [--probe-focus surface|camera] [--live-probes] [--probe-feedback] "
    "[--probe-states] [--probe-rays] "
    "[--ray-pass 0] "
    "[--ray-decode-alpha] "
    "[--local-shadows off|hard|pcf|soft] [--source-radius M] [--shadow-tile 128|256|512] "
    "[--shadow-samples 4..64] [--shadow-updates 1..4] [--shadow-bias TEXELS] "
    "[--output NEW_DIR]";
uint32_t number(std::string_view str, uint32_t min = 1, uint32_t max = UINT32_MAX) {
    uint32_t n{};
    const auto end    = str.data() + str.size();
    const auto parsed = std::from_chars(str.data(), end, n);
    if (parsed.ec != std::errc{} || parsed.ptr != end || n < min || n > max)
        throw std::invalid_argument("Invalid number or out of range: " + std::string(str));
    return n;
}
struct Options {
    std::string scene, focus;
    Settings settings;
    render_tools::ShadowOptions shadows;
    unsigned workers = 0, samples = 64, batch = 16, view = 1;
    bool studio = false, compare = false, checkpoints = false, validation = true;
    bool probes = false, probeRays = false, decodeAlpha = false, liveProbes = false,
         feedback = false, states = false, motion = false;
    uint32_t rayPass     = 0;
    uint32_t probePasses = 1, probeResolution = 10, probeFrames = 0;
    float exposure = 1;
    fs::path output;
    Options(int argc, char** argv) {
        if (argc < 2) throw std::invalid_argument(usage);
        bool resolutionGiven = false;
        scene                = argv[1];
        if (scene == "room" || scene == "bounce") settings.width = settings.height = 256;
        for (int i = 2; i < argc; ++i) {
            const std::string_view flag = argv[i];
            if (shadows.parse(flag, i, argc, argv)) continue;
            if (flag == "--studio")
                studio = true;
            else if (flag == "--compare")
                compare = true;
            else if (flag == "--ray-decode-alpha")
                decodeAlpha = true;
            else if (flag == "--probe-motion")
                motion = true;
            else if (flag == "--probe-states")
                states = feedback = liveProbes = true;
            else if (flag == "--probe-feedback")
                feedback = liveProbes = true;
            else if (flag == "--live-probes")
                liveProbes = true;
            else if (flag == "--probe-rays")
                probeRays = true;
            else if (flag == "--probes")
                probes = compare = true;
            else if (flag == "--no-validation")
                validation = false;
            else if (flag == "--checkpoints")
                checkpoints = true;
            else if (++i == argc)
                throw std::invalid_argument(usage);
            else if (flag == "--grid") {
                settings.pixel_grid = number(argv[i], 1, 8);
                if (!std::has_single_bit(settings.pixel_grid))
                    throw std::invalid_argument("Choose a 1, 2, 4 or 8 sample grid");
            } else if (flag == "--output") {
                output = argv[i];
                if (output.empty() || fs::exists(output))
                    throw std::invalid_argument("Choose a new --output directory");
            } else if (flag == "--size") {
                std::string_view size = argv[i];
                const auto sep        = size.find('x');
                if (sep == size.npos) throw std::invalid_argument("Expected --size WIDTHxHEIGHT");
                settings.width  = number(size.substr(0, sep), 1, 8192);
                settings.height = number(size.substr(sep + 1), 1, 8192);
            } else if (flag == "--probe-passes") {
                probePasses = number(argv[i], 1, UINT32_MAX / ProbeSettings::rays_per_probe);
                probes = compare = true;
            } else if (flag == "--probe-focus") {
                focus = argv[i];
                if (focus != "surface" && focus != "camera")
                    throw std::invalid_argument("Expected --probe-focus surface or camera");
            } else if (flag == "--probe-frames") {
                probeFrames = number(argv[i]);
            } else if (flag == "--ray-pass") {
                rayPass   = number(argv[i], 0);
                probeRays = true;
            } else if (flag == "--probe-resolution") {
                probeResolution = number(argv[i], 2, 64);
                resolutionGiven = true;
            } else if (flag == "--samples")
                samples = number(argv[i]);
            else if (flag == "--batch")
                batch = number(argv[i]);
            else if (flag == "--view")
                view = number(argv[i]);
            else if (flag == "--seed")
                settings.seed = number(argv[i], 0);
            else if (flag == "--bounces")
                settings.bounces = number(argv[i], 0, 64);
            else if (flag == "--threads")
                workers = number(argv[i], 1, 256);
            else if (flag == "--exposure") {
                std::string_view s = argv[i];
                const auto end     = s.data() + s.size();
                const auto result  = std::from_chars(s.data(), end, exposure);
                if (result.ec != std::errc{} || result.ptr != end ||
                    !(exposure > 0 && std::isfinite(exposure)))
                    throw std::invalid_argument("Expected positive finite exposure");
            } else
                throw std::invalid_argument(usage);
        }
        if (!focus.empty() && !motion)
            throw std::invalid_argument("--probe-focus requires --probe-motion");
        if (motion) {
            if (focus.empty()) focus = "surface";
            if (probeRays || liveProbes || probes || decodeAlpha || checkpoints)
                throw std::invalid_argument(
                    "Use --probe-motion independently from other probe modes and checkpoints");
            if (!probeFrames) probeFrames = 120;
            if (probeFrames < 8 || probeFrames > 4096 || probeResolution < 4)
                throw std::invalid_argument(
                    "Motion requires 8 to 4096 frames and resolution of at least 4");
            compare = true;
        }
        if (decodeAlpha && !liveProbes) probeRays = true;
        if (liveProbes) {
            if (probeRays || probes)
                throw std::invalid_argument(
                    "Use --live-probes, --probe-feedback or --probe-states separately from "
                    "--probes, "
                    "--probe-passes and --probe-rays");
            if (probeFrames > UINT32_MAX - 27) throw std::invalid_argument("Too many probe frames");
            if (!probeFrames) probeFrames = 120;
            probes = compare = true;
        } else if (!probeRays && !motion && (resolutionGiven || probeFrames))
            probes = compare = true;
        if (probeRays && (compare || checkpoints || settings.pixel_grid))
            throw std::invalid_argument(
                "--probe-rays compares intersections. Run --probes or camera comparisons "
                "separately.");
        if (studio && (scene == "room" || scene == "bounce"))
            throw std::invalid_argument("--studio only applies to imported scenes");
        if (shadows.enabled() && !compare)
            throw std::invalid_argument("Use --compare to evaluate GPU shadow maps");
        if (!compare && !probeRays && !validation)
            throw std::invalid_argument("--no-validation requires --compare or --probe-rays");
#ifndef PATH_VULKAN
        if (probeRays || liveProbes || motion)
            throw std::invalid_argument("GPU probe rays require a graphics build");
        if (compare) throw std::invalid_argument("--compare requires a graphics build");
#endif
        if (compare && !settings.pixel_grid) settings.pixel_grid = 1;
        const auto grid = settings.pixel_grid;
        if (grid && samples % (grid * grid))
            throw std::invalid_argument("Sample count must cover complete subpixel grids");
        if (compare && std::max(settings.width, settings.height) * grid > 8192)
            throw std::invalid_argument("Vulkan comparison exceeds 8192 pixels on one axis");
    }
    fs::path directory() const {
        if (!output.empty()) {
            if (!fs::create_directories(output))
                throw std::runtime_error("Output directory already exists");
            return output;
        }
        const fs::path root = motion       ? "build/benchmarks/probe-motion"
                              : states     ? "build/benchmarks/probe-states"
                              : feedback   ? "build/benchmarks/probe-feedback"
                              : liveProbes ? "build/benchmarks/probe-lighting"
                              : probeRays  ? "build/benchmarks/probe-rays"
                                           : "build/benchmarks/path";
        fs::create_directories(root);
        for (unsigned i = 1; i < 100000; ++i) {
            const auto next = root / ("run-" + std::to_string(i));
            if (fs::create_directory(next)) return next;
        }
        throw std::runtime_error("Choose an explicit --output path");
    }
};

Scene load(const Options& o, ModelInfo& info, Lighting& light, const char*& sky) {
    if (o.scene == "room" || o.scene == "bounce") return room(o.scene == "room", info, light);
    const auto file = bench::modelPath(o.scene).string();
    sky             = bench::panoramaPath(o.scene, o.studio);
    assets::Model model;
    std::string error;
#ifdef PATH_ASSET_IO
    assets::Catalog catalog;
    const auto source = catalog.resolve(file);
    if (!source)
        throw std::runtime_error("Missing scene " + file + ". See docs/RENDER_BENCHMARKS.md");
    if (!assets::prepare_model(*source, catalog, false, model, error))
        throw std::runtime_error(error);
#else
    if (!assets::read_cooked(file, model, error))
        throw std::runtime_error("Expected a cooked .emodel file: " + error);
#endif
    auto scene = Scene::from_model(std::move(model), info);
    const auto radius =
        bench::fit(info, float(o.settings.width) / o.settings.height, o.scene == "spheres");
    bench::lightScene(light, info, radius, o.scene, o.studio);
    if (sky && !assets::load_panorama(sky, scene.panorama, error)) throw std::runtime_error(error);
    return scene;
}

void compareImages(const fs::path& root, const Capture& rt, const PathTracer& tracer,
                   const Lighting& light, const Image& beauty, const Image& direct,
                   const Image& indirect) {
    Error full, lamps, ambient, open, punctual;
    const auto primary    = tracer.image(Layer::primary);
    const auto unoccluded = tracer.image(Layer::unoccluded_sky);
    const auto coverage   = tracer.coverage();
    const auto refAmbient = difference(beauty, direct, false);
    const auto rtAmbient  = difference(rt.lit, rt.direct, false);
    double bounced        = 0;
    auto visible          = coverage;
    for (size_t i = 0; i < visible.size(); ++i) {
        visible[i] = coverage[i] == 1 && rt.coverage[i] > .999f ? 1.f : 0.f;
        if (!visible[i]) continue;
        full.add(beauty.pixels[i], rt.lit.pixels[i]);
        lamps.add(direct.pixels[i], rt.direct.pixels[i]);
        punctual.add(primary.pixels[i], rt.direct.pixels[i]);
        ambient.add(refAmbient.pixels[i], rtAmbient.pixels[i]);
        open.add(unoccluded.pixels[i], rtAmbient.pixels[i]);
        bounced += luminance(indirect.pixels[i]);
    }
    save(root / "unoccluded-sky", unoccluded, light.exposure);
    save(root / "vulkan", rt.lit, light.exposure);
    save(root / "vulkan-direct", rt.direct, light.exposure);
    save(root / "primary", primary, light.exposure);
    save(root / "direct-error", difference(rt.direct, primary, true), light.exposure);
    save(root / "vulkan-ambient", rtAmbient, light.exposure);
    save(root / "traced-ambient", refAmbient, light.exposure);
    save(root / "error", difference(beauty, rt.lit, true), light.exposure);
    save(root / "ambient-error", difference(refAmbient, rtAmbient, true), light.exposure);
    Image mask{beauty.width, beauty.height, {}};
    for (float v : visible)
        mask.pixels.push_back({v, v, v});
    save(root / "comparison-mask", mask, 1);
    // Preserve the original direct metric (including mesh lights) for old reports.
    // Match the Vulkan direct view separately, excluding illumination from meshes.
    constexpr auto columns =
        "layer,opaque_pixels,rmse_rgb,mae_rgb,max_abs,reference_luminance,vulkan_luminance\n";
    std::ostringstream report;
    report << std::setprecision(9) << columns;
    full.write(report, "beauty");
    lamps.write(report, "direct");
    ambient.write(report, "sky_and_bounce");
    open.write(report, "unoccluded_sky");
    std::ofstream metrics;
    metrics.exceptions(std::ios::failbit | std::ios::badbit);
    metrics.open(root / "comparison.csv");
    metrics << report.str();
    metrics.close();
    metrics.open(root / "shadow-comparison.csv");
    metrics << std::setprecision(9) << columns;
    punctual.write(metrics, "primary");
    metrics.close();
    std::cout << report.str() << "Traced indirect mean on common opaque pixels "
              << bounced / full.count << "\n";
}

#ifdef PATH_VULKAN
int probeRayStudy(const Options& o, Scene scene, const ModelInfo& info, Lighting light,
                  const char* panorama) {
    const auto& s = o.settings;
    Engine app;
    RendererOptions options;
    options.validation = o.validation;
    options.probe_rays = true;
    if (!app.open(int(s.width), int(s.height), "Probe traversal comparison", {}, nullptr, panorama,
                  options))
        throw std::runtime_error("Could not open the ray comparison renderer");
    if (!app.stats().ray_queries) {
        std::cerr << "Vulkan ray queries unavailable. Ordinary rendering and --probes remain "
                     "available.\n";
        return 77;
    }
    // Fixtures can have anonymous materials. Give each one an explicit ID in
    // the shared snapshot before either backend builds its hierarchy.
    for (auto& d : scene.draws) {
        if (!d.object_id) d.object_id = ObjectId::create();
        if (!d.material.material_id) d.material.material_id = MaterialId::create();
    }
    const auto decoded = o.decodeAlpha ? rays::decodeAlpha(scene) : 0;
    const auto draws   = app.upload_scene(scene);
    if (draws.empty()) throw std::runtime_error(app.asset_error());
    const ProbeRaySettings settings{fitProbes(info, o.probeResolution), s.seed, o.rayPass};
    const auto root  = o.directory();
    auto gpu         = rays::capture(app, draws, info.views[o.view - 1].camera, light, settings,
                                     o.probeFrames, root);
    gpu.decodedAlpha = decoded;
    rays::validate(root, scene, settings, gpu);
    PathTracer tracer(std::move(scene), o.workers);
    if (rays::report(root, o.scene, settings, tracer, gpu).directionErrors)
        throw std::runtime_error("GPU ray directions differ from the CPU sampling pattern");
    std::ofstream command(root / "run.txt", std::ios::app);
    command << "path_trace " << std::quoted(o.scene) << " --probe-rays --probe-resolution "
            << o.probeResolution << " --seed " << s.seed << " --ray-pass " << o.rayPass
            << " --view " << o.view << " --size " << s.width << "x" << s.height;
    o.shadows.write(command);
    if (o.workers) command << " --threads " << o.workers;
    if (o.probeFrames) command << " --probe-frames " << o.probeFrames;
    if (o.decodeAlpha) command << " --ray-decode-alpha";
    if (o.studio) command << " --studio";
    if (!o.validation) command << " --no-validation";
    command << "\n";
    return 0;
}
#endif

int run(const Options& o) {
    const auto start = Clock::now();
    ModelInfo info;
    Lighting lighting;
    const char* panorama = nullptr;
    auto scene           = load(o, info, lighting, panorama);
    lighting.exposure    = o.exposure;
    o.shadows.sizeSources(info);
    lighting.local_shadows = o.shadows.settings;
    if (o.shadows.enabled() || o.shadows.sourceRadius) lighting.light_mode = LightMode::clustered;
    if (o.view > info.views.size()) throw std::invalid_argument("View out of range");
#ifdef PATH_VULKAN
    if (o.probeRays) return probeRayStudy(o, std::move(scene), info, lighting, panorama);
#endif
    const auto& camera = info.views[o.view - 1].camera;
    auto s             = o.settings;
#ifdef PATH_VULKAN
    if (o.states) s.sky_visibility_start = fitProbes(info, o.probeResolution).spacing;
#endif
    std::cout << "Scene " << o.scene << "   view " << o.view << "   " << s.width << "x" << s.height
              << "   samples " << o.samples << "   bounces " << s.bounces << "   seed " << s.seed
              << (s.pixel_grid ? "   grid " + std::to_string(s.pixel_grid) + "x" +
                                     std::to_string(s.pixel_grid)
                               : "   jittered")
              << "\n"
              << std::flush;
    size_t decodedAlpha = 0;
#ifdef PATH_VULKAN
    if (o.motion) {
        Raster raster(scene, panorama, camera, s, o.validation, {}, true, true);
        if (!raster.stats().ray_queries) {
            std::cerr << "Vulkan ray queries unavailable. Ordinary rendering and --probes remain "
                         "available.\n";
            return 77;
        }
        const auto root = o.directory();
        auto log        = rays::file(root / "motion.txt");
        std::ostringstream command;
        command << std::setprecision(9) << "path_trace " << std::quoted(o.scene)
                << " --probe-motion --view " << o.view << " --size " << s.width << 'x' << s.height
                << " --samples " << o.samples << " --bounces " << s.bounces << " --seed " << s.seed
                << " --batch " << o.batch << " --exposure " << o.exposure << " --grid "
                << s.pixel_grid << " --probe-resolution " << o.probeResolution << " --probe-frames "
                << o.probeFrames << " --probe-focus " << o.focus;
        o.shadows.write(command);
        if (o.workers) command << " --threads " << o.workers;
        if (o.studio) command << " --studio";
        if (!o.validation) command << " --no-validation";
        log << command.str() << '\n'
            << "Frames in flight " << raster.stats().frames_in_flight << "\n";
#ifdef PATH_ASSET_IO
        log << "Preview stops 0 2 4\n";
#endif
        log << "Reserve zoom capacity during warmup\n";
        std::cout << "Output " << root.string() << std::endl;
        reference::motion::Study benchmark(raster, info, s, camera, lighting, o.probeResolution,
                                           o.probeFrames, o.workers, o.samples, o.batch, root);
        if (o.scene == "bounce") {
            log << "Continuous motion controls\n";
            benchmark.continuous();
            benchmark.edits(scene);
        }
        const auto depth = benchmark.scroll(std::move(scene), o.focus == "surface");
        log << "Focus depth " << depth << '\n';
        log << "Completed in " << seconds(start) << " s\n";
        return 0;
    }
    if (o.decodeAlpha) decodedAlpha = rays::decodeAlpha(scene);
#endif
    const auto loaded = seconds(start);
    std::optional<Capture> gpu;
#ifdef PATH_VULKAN
    std::optional<Raster> renderer;
    std::optional<ProbeComparison> measured;
    if (o.compare) {
        std::span<const EffectProgram> programs;
        if (o.probes) {
            programs            = sandbox::programs;
            lighting.light_mode = LightMode::clustered;
        }
        renderer.emplace(scene, panorama, camera, s, o.validation, programs, o.probeFrames != 0,
                         o.liveProbes);
        if (o.liveProbes && !renderer->stats().ray_queries) {
            std::cerr << "Vulkan ray queries unavailable. Ordinary rendering and --probes remain "
                         "available.\n";
            return 77;
        }
        gpu = renderer->baseline(lighting);
        if (o.shadows.enabled()) {
            const auto shadows = renderer->stats().local_shadows;
            std::cout << "Local atlas after direct pass   " << shadows.updated << " updates   "
                      << shadows.reused << " reused   " << shadows.deferred << " deferred   "
                      << shadows.atlas_bytes << " bytes\n";
        }
        if (!o.probes) renderer.reset();
    }
#endif
    const auto build = Clock::now();
    PathTracer tracer(std::move(scene), o.workers);
    const auto built  = seconds(build);
    const auto& stats = tracer.stats();
    const auto root   = o.directory();
    std::ofstream log;
    log.exceptions(std::ios::failbit | std::ios::badbit);
    log.open(root / "run.txt");
    auto report = [&](const auto& message) {
        std::cout << message << std::endl;
        log << message << std::endl;
    };
    report("Output " + root.string());
    std::ostringstream command;
    command << std::setprecision(9) << "path_trace " << std::quoted(o.scene) << " --view " << o.view
            << " --size " << s.width << "x" << s.height << " --samples " << o.samples
            << " --bounces " << s.bounces << " --batch " << o.batch << " --seed " << s.seed
            << " --exposure " << lighting.exposure;
    o.shadows.write(command);
    if (o.workers) command << " --threads " << o.workers;
    if (o.studio) command << " --studio";
    if (o.compare) command << " --compare";
    if (o.decodeAlpha) command << " --ray-decode-alpha";
    if (o.liveProbes)
        command << (o.states     ? " --probe-states"
                    : o.feedback ? " --probe-feedback"
                                 : " --live-probes")
                << " --probe-resolution " << o.probeResolution;
    else if (o.probes)
        command << " --probes --probe-passes " << o.probePasses << " --probe-resolution "
                << o.probeResolution;
    if (o.probeFrames) command << " --probe-frames " << o.probeFrames;
    if (s.pixel_grid) command << " --grid " << s.pixel_grid;
    if (!o.validation) command << " --no-validation";
    if (o.checkpoints) command << " --checkpoints";
    log << command.str() << "\n";
    log << "Camera " << camera.position.x << " " << camera.position.y << " " << camera.position.z
        << " yaw " << camera.yaw << " pitch " << camera.pitch << " focal " << camera.focal_length
        << "\n";
    report(std::to_string(stats.triangles) + " triangles   " +
           std::to_string(stats.unique_triangles) + " unique   " + std::to_string(stats.instances) +
           " instances   " + std::to_string(stats.nodes) + " BVH nodes");
    report(std::to_string(stats.light_triangles) + " light triangles   " +
           std::to_string(stats.textures) + " textures   " + std::to_string(stats.texture_bytes) +
           " texture bytes   " + std::to_string(stats.skipped_degenerate) +
           " degenerate triangles skipped");
    if (o.decodeAlpha)
        report("Decoded BC3 alpha maps for CPU and GPU " + std::to_string(decodedAlpha));
    report("Load " + std::to_string(loaded) + " s   build " + std::to_string(built) + " s");
    for (const auto& note : stats.notes)
        report("Note: " + note);
    if (!lighting.points.empty() || !lighting.spots.empty())
        report(o.shadows.enabled() ? "Vulkan local shadow filter " + std::string(o.shadows.name())
                                   : "Vulkan camera surfaces receive unshadowed local lights.");
    if (stats.light_triangles)
        report("Note: the baseline Vulkan renderer has no illumination from emissive triangles.");
    if (gpu)
        report(
            "Comparison uses opaque pixels shared by both renderers. The baseline uses an explicit "
            "direct-light view.");
#ifdef PATH_VULKAN
    if (o.probes) {
        const auto grid = fitProbes(info, o.probeResolution);
        const ProbeSettings fill{o.probePasses, s.seed, s.bounces};
        const auto begin = Clock::now();
        LiveProbes live;
        if (o.liveProbes)
            live = reference::live::compare(*renderer, lighting, tracer, grid, s.seed,
                                            o.probeFrames, o.workers, root,
                                            o.states     ? reference::live::Mode::states
                                            : o.feedback ? reference::live::Mode::feedback
                                                         : reference::live::Mode::firstHit);
        auto volume        = o.liveProbes ? live.last : tracer.fill_probes(grid, lighting, fill);
        const auto elapsed = seconds(begin);
        std::ostringstream summary;
        summary << std::setprecision(9) << "Probes " << grid.counts[0] << "x" << grid.counts[1]
                << "x" << grid.counts[2] << "   origin " << grid.origin.x << " " << grid.origin.y
                << " " << grid.origin.z << "   spacing " << grid.spacing << "   bytes "
                << volume->data().size_bytes() << "   passes "
                << (o.liveProbes ? live.updates : fill.passes) << "   rays/pass "
                << uint64_t(grid.size()) * ProbeSettings::rays_per_probe
                << (o.liveProbes ? "   study " : "   fill ") << elapsed << " s";
        report(summary.str());
        measured.emplace().capture(*renderer, lighting, std::move(volume), root,
                                   o.liveProbes ? 0 : o.probeFrames,
                                   o.liveProbes ? &live : nullptr);
        if (o.states) {
            const auto c = live.last->counts();
            report("Probe states   valid " + std::to_string(c.valid) + "   relocated " +
                   std::to_string(c.relocated) + "   inactive " + std::to_string(c.inactive));
            report(
                "Regular and classified HDR matched their captured volumes. Both used feedback. "
                "Timings exclude convergence replay.");
        } else if (o.feedback)
            report(
                "Feedback off and on matched their captured volumes. The first update, sky, "
                "emission and distance data agreed. Timings exclude convergence replay.");
        else if (o.liveProbes)
            report("Live HDR matched both captured volumes exactly. Timings exclude diagnostics.");
        renderer.reset();
    }
#endif
    std::ofstream progress;
    progress.exceptions(std::ios::failbit | std::ios::badbit);
    progress.open(root / "progress.csv");
    progress << "spp,trace_seconds,rays,shadow_rays\n";
    double elapsed     = 0;
    uint64_t milestone = 1;
    while (stats.samples < o.samples) {
        uint32_t count = std::min(o.batch, o.samples - stats.samples);
        if (o.checkpoints) count = uint32_t(std::min<uint64_t>(count, milestone - stats.samples));
        const auto batch = Clock::now();
        tracer.render(camera, lighting, s, count);
        elapsed += seconds(batch);
        progress << stats.samples << ',' << elapsed << ',' << stats.rays << ',' << stats.shadow_rays
                 << std::endl;
        report(std::to_string(stats.samples) + " spp   " + std::to_string(elapsed) + " s   " +
               std::to_string((stats.rays + stats.shadow_rays) / elapsed / 1.e6) +
               " million rays/s");
        if (o.checkpoints && stats.samples == milestone) {
            if (stats.samples < o.samples)
                save(root / ("sample-" + std::to_string(stats.samples)), tracer.image(),
                     lighting.exposure);
            milestone *= 4;
        }
    }
    const auto beauty = tracer.image(), direct = tracer.image(Layer::direct),
               indirect = tracer.image(Layer::indirect);
    save(root / "reference", beauty, lighting.exposure);
    save(root / "direct", direct, lighting.exposure);
    save(root / "environment", tracer.image(Layer::environment), lighting.exposure);
    save(root / "indirect", indirect, lighting.exposure);
    report("Mean linear luminance " + std::to_string(mean(beauty)) + "   indirect " +
           std::to_string(mean(indirect)));
    if (gpu) compareImages(root, *gpu, tracer, lighting, beauty, direct, indirect);
#ifdef PATH_VULKAN
    if (measured)
        measured->compare(root, tracer, *gpu, beauty, lighting.exposure, s.sky_visibility_start);
#endif
    report("Completed in " + std::to_string(seconds(start)) + " s");
    return 0;
}
}  // namespace
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--help") {
            std::cout << usage << "\n";
            return 0;
        }
        return run(Options(argc, argv));
    } catch (const std::exception& e) {
        std::cerr << "path_trace: " << e.what() << "\n";
        return 1;
    }
}
