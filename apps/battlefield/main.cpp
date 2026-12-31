#include <charconv>
#include <cmath>
#include <fstream>
#include <thread>

#include "field.h"
#include "field_probes.h"
#include "live.h"
#include "measure.h"
#include "play.h"
#include "styles.h"
#include "trace_paths.h"
#include "viewer.h"

namespace {
using namespace engine;
using battlefield::Recording;
struct Options {
    battlefield::Workload run;
    RendererOptions renderer;
    unsigned players = 2048, ticks = 720, seed = 2026;
    bool benchmark = false, cap = false, history = false;
    const char* replay    = nullptr;
    const char* capture   = nullptr;
    Submission submission = Submission::Instanced;
};

unsigned number(std::string_view value) {
    unsigned n;
    const auto end    = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end)
        throw std::invalid_argument("expected unsigned integer");
    return n;
}

Options parse(int argc, char** argv) {
    Options opt;
    auto& r       = opt.run;
    bool generate = false;
    for (int i = 1; i < argc; ++i) {
        std::string_view flag = argv[i];
        if (r.aa.parse(flag, i, argc, argv)) continue;
        if (flag == "--live-probes" || flag == "--probe-history") {
            opt.renderer.probe_rays = true;
            opt.history |= flag == "--probe-history";
            continue;
        }
        if (flag == "--no-validation") {
            opt.renderer.validation = false;
            continue;
        }
        if (flag == "--cascades") {
            r.cascades = true;
            continue;
        }
        if (flag == "--profile-graph") {
            opt.benchmark  = true;
            r.profileGraph = true;
            continue;
        }
        if (flag == "--benchmark") {
            opt.benchmark = true;
            continue;
        }
        if (++i == argc || !*argv[i]) throw std::invalid_argument("missing option value");
        if (flag == "--replay")
            opt.replay = argv[i];
        else if (flag == "--capture")
            opt.capture = argv[i];
        else if (flag == "--camera")
            r.camera = argv[i];
        else if (flag == "--scene")
            r.scene = argv[i];
        else if (flag == "--mode")
            r.mode = argv[i];
        else if (flag == "--frames-in-flight") {
            opt.renderer.frames_in_flight = number(argv[i]);
            if (!opt.renderer.frames_in_flight || opt.renderer.frames_in_flight > 2)
                throw std::invalid_argument("--frames-in-flight must be 1 or 2");
        } else if (flag == "--frames")
            r.frames = number(argv[i]);
        else if (flag == "--warmup")
            r.warmup = number(argv[i]);
        else if (flag == "--fps") {
            r.fps   = number(argv[i]);
            opt.cap = true;
        } else if (flag == "--time") {
            size_t used;
            r.start = std::stod(argv[i], &used);
            if (argv[i][used] || !std::isfinite(r.start) || r.start < 0)
                throw std::invalid_argument("expected nonnegative time in seconds");
        } else {
            generate = true;
            if (flag == "--players")
                opt.players = number(argv[i]);
            else if (flag == "--ticks")
                opt.ticks = number(argv[i]);
            else if (flag == "--seed")
                opt.seed = number(argv[i]);
            else
                throw std::invalid_argument("unknown option");
        }
    }
    if (r.scene != "dusk" && r.scene != "classic") throw std::invalid_argument("unknown scene");
    if (r.camera.empty()) r.camera = r.dusk() ? "breach" : "gate";
    if ((opt.replay && generate) || (opt.benchmark && opt.capture) ||
        (opt.history && (opt.benchmark || opt.capture)) || !r.fps || !r.frames ||
        r.warmup > 1000000 || r.frames > 1000000 ||
        (r.camera != "gate" && r.camera != "overview" && r.camera != "breach"))
        throw std::invalid_argument("invalid combination, frame count or camera");
    if (r.mode == "individual")
        opt.submission = Submission::Individual;
    else if (r.mode == "instanced")
        opt.submission = Submission::Instanced;
    else if (r.mode == "indirect")
        opt.submission = Submission::Indirect;
    else if (r.mode == "gpu")
        opt.submission = Submission::GpuCull;
    else if (r.mode == "occlusion")
        opt.submission = Submission::GpuOcclusion;
    else
        throw std::invalid_argument("unknown submission mode");
    r.aa.select(!opt.capture && !opt.benchmark && !opt.history);
    if (opt.replay && opt.capture) experiment::check_trace_paths({opt.replay, opt.capture});
    return opt;
}

Recording load(const Options& opt) {
    if (!opt.replay) return {opt.players, opt.ticks, opt.seed};
    std::ifstream input(opt.replay);
    siege::Replay trace(input);
    return Recording(trace);
}

int run(const Options& opt) {
    const auto recording = load(opt);
    const auto& r        = opt.run;
    if (r.start > recording.duration() ||
        ((opt.benchmark || opt.history) &&
         r.start + double(r.warmup + r.frames - 1) / r.fps > recording.duration()))
        throw std::invalid_argument("requested time exceeds the recording duration");
    const bool dusk = r.dusk();
    const EffectProgram sunset{LIVE_SHADER_DIR "dusk.frag.spv",
                               LIVE_SHADER_DIR "dusk_resolve.frag.spv"};
    const std::array programs{dusk ? sunset : sandbox::programs.front()};
    Engine app;
    if (!app.open(800, 450,
                  "Breach   /   WASD fly   •   Drag to look   •   Space pause   •   T shading   •  "
                  " O outlines   •   Esc exit",
                  programs, ASSET_DIR, nullptr, opt.renderer))
        return 1;
    battlefield::FieldProbes probes(app, opt.renderer.probe_rays);
    if (opt.history && !probes.enabled) return 77;
    battlefield::Field assets(app, dusk);
    const auto& field = assets.field;
    std::vector<Instance> units(recording.players());
    const auto scene = assets.scene(units, opt.submission);
    Camera eye{{-3.35f, 4.45f, -13.5f}, 2.911f, -.041f};
    if (r.camera == "gate") eye = {{5, 4.8f, 11.2f}, -.44f, -.205f};
    if (r.camera == "overview") eye = {{-22, 48, 0}, 1.5707963f, -1.2f};
    Lighting light{{-.74f, 1, .53f}, {4.6f, 4.08f, 3.55f}};
    if (dusk) light = {{.405f, .264f, 1}, {6.8f, 3.35f, 1.45f}};
    light.shadow_extent    = 58;
    light.cascaded_shadows = r.cascades;
    sandbox::Style style{.outline_pixels = 1, .fog_density = .004f};
    auto draw = [&](double time, const char* path = nullptr) {
        const auto start = profile::Clock::now();
        battlefield::sample_armies(recording, time, units, dusk);
        assets.animate(float(time));
        const auto sample_ms = profile::elapsed_ms(start);
        auto lighting        = style.apply(light, float(time));
        if (dusk) {
            const auto p           = battlefield::Field::brazier;
            lighting.parameters[6] = {p.x, p.y, p.z, 0};
        }
        r.aa.apply(lighting);
        probes.apply(lighting, eye);
        if (!app.render(eye, field, {}, lighting, path, scene))
            throw std::runtime_error("render failed");
        probes.submitted();
        return sample_ms;
    };
    if (opt.history) {
        battlefield::probe_history(app, r, probes, draw);
    } else if (opt.capture) {
        // A single cold submission cannot show motion or accumulated coverage.
        if (probes.enabled || r.aa.temporal())
            for (int i = probes.enabled ? 40 : 16; i > 0; --i)
                draw(std::max(0., r.start - double(i) / r.fps));
        draw(r.start, opt.capture);
    } else if (opt.benchmark)
        battlefield::measure(app, recording, r, eye, scene, draw);
    else {
        sandbox::Viewer viewer(sandbox::courtyard);
        viewer.flight.max.y      = 95;
        viewer.flight.fast_speed = 23;
        bool paused              = false;
        double time              = r.start;
        while (viewer.poll(app, eye)) {
            auto begin = profile::Clock::now();
            style.toggle(viewer.actions, sandbox::pbr);
            if (viewer.actions.toggle_pause) paused = !paused;
            if (!paused) {
                const auto previous = time;
                time                = std::fmod(time + viewer.elapsed, recording.duration());
                if (time < previous) {
                    app.reset_history();
                    probes.reset();
                }
            }
            draw(time);
            if (opt.cap)
                std::this_thread::sleep_until(begin + std::chrono::duration<double>(1. / r.fps));
        }
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc > 1 && std::string_view(argv[1]) == "--play")
        return battlefield::run_play(argc - 2, argv + 2);
#ifdef BATTLEFIELD_SESSIONS
    if (argc > 1 && std::string_view(argv[1]) == "--live")
        return battlefield::run_live(argc - 2, argv + 2);
#endif
    return run(parse(argc, argv));
} catch (const std::exception& e) {
    std::cerr << "battlefield: " << e.what()
              << "\n"
                 "Usage: "
                 "battlefield --play [--players N] [--demo] [--single-shadow] [--live-probes]\n"
                 "           [--capture FILE.png --tick N | --frames DIR]\n"
#ifdef BATTLEFIELD_SESSIONS
                 "       battlefield --live (--replay FILE | --players N --ticks N) [--player ID] "
                 "[--port N] [--metrics FILE] [--live-probes]\n"
#endif
                 "       "
                 "battlefield [--replay FILE | --players N --ticks N --seed N] [--time SECONDS] "
                 "[--fps N]\n"
                 "    [--scene dusk|classic] [--camera breach|gate|overview] [--cascades] "
                 "[--live-probes]\n"
                 "    [--mode individual|instanced|indirect|gpu|occlusion]\n"
                 "    [--capture FILE.png | --benchmark [--profile-graph] | --probe-history] "
                 "[--frames N --warmup N]\n"
                 "    [--geometry auto|legacy|reference|gpu|hiz|predict] [--aa "
                 "off|spatial|temporal] [--taa-view color|motion|rejection|weight] "
                 "[--scale 0.5..1]\n"
                 "    [--frames-in-flight 1|2] [--no-validation]\n";
    return 1;
}
