#include <charconv>
#include <cmath>
#include <fstream>
#include <thread>

#include "measure.h"
#include "styles.h"
#include "viewer.h"

namespace {
using namespace engine;
using battlefield::Recording;
struct Options {
    battlefield::Workload run;
    unsigned players = 2048, ticks = 720, seed = 2026;
    bool benchmark = false, cap = false;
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
        else if (flag == "--mode")
            r.mode = argv[i];
        else if (flag == "--frames")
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
    if ((opt.replay && generate) || (opt.benchmark && opt.capture) || !r.fps || !r.frames ||
        r.warmup > 1000000 || r.frames > 1000000 || (r.camera != "gate" && r.camera != "overview"))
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
        (opt.benchmark && r.start + double(r.warmup + r.frames - 1) / r.fps > recording.duration()))
        throw std::invalid_argument("requested time exceeds the recording duration");
    Engine app;
    if (!app.open(800, 450,
                  "Breach   /   WASD fly   •   Drag to look   •   Space pause   •   T shading   •  "
                  " O outlines   •   Esc exit",
                  std::span{sandbox::programs}.first<1>()))
        return 1;
    const auto field    = app.load_model(ASSET_DIR "battlefield/field.gltf");
    const auto detailed = app.load_mesh(ASSET_DIR "battlefield/footman.gltf");
    const auto proxy    = app.load_mesh(ASSET_DIR "battlefield/footman_far.gltf");
    const std::array colors{app.load_texture(ASSET_DIR "battlefield/coral.png"),
                            app.load_texture(ASSET_DIR "battlefield/lagoon.png")};
    if (field.empty() || !detailed.id || !proxy.id || !colors[0].id || !colors[1].id)
        throw std::runtime_error("unable to load battlefield assets");
    std::array<InstanceModel, 2> models;
    for (unsigned i = 0; i < models.size(); ++i) {
        Draw soldier{detailed, {colors[i]}, {}};
        sandbox::outline(soldier.material);
        Draw distant{proxy, {colors[i]}, {}};
        models[i] = {soldier, distant, 1, 1.28f, 20};
    }
    const std::array<Occluder, 2> walls{{{-64, 0, -4, 4.6f, 0}, {4, 0, 64, 4.6f, 0}}};
    const auto poses = battlefield::gait();
    std::vector<Instance> units(recording.players());
    const InstanceScene scene{models, units, poses, battlefield::joints, opt.submission, walls};
    Camera eye = r.camera == "gate" ? Camera{{5, 4.8f, 11.2f}, -.44f, -.205f}
                                    : Camera{{-22, 48, 0}, 1.5707963f, -1.2f};
    Lighting light{{-.74f, 1, .53f}, {4.6f, 4.08f, 3.55f}};
    light.shadow_extent = 58;
    sandbox::Style style{.outline_pixels = 1, .fog_density = .004f};
    auto draw = [&](double time) {
        const auto start = profile::Clock::now();
        recording.sample(time, units);
        const auto sample_ms = profile::elapsed_ms(start);
        if (!app.render(eye, field, {}, style.apply(light), opt.capture, scene))
            throw std::runtime_error("render failed");
        return sample_ms;
    };
    if (opt.capture)
        draw(r.start);
    else if (opt.benchmark)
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
            if (!paused) time = std::fmod(time + viewer.elapsed, recording.duration());
            draw(time);
            if (opt.cap)
                std::this_thread::sleep_until(begin + std::chrono::duration<double>(1. / r.fps));
        }
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) try {
    return run(parse(argc, argv));
} catch (const std::exception& e) {
    std::cerr
        << "battlefield: " << e.what()
        << "\n"
           "Usage: battlefield [--replay FILE | --players N --ticks N --seed N] [--time SECONDS] "
           "[--fps N]\n"
           "    [--camera gate|overview] [--mode individual|instanced|indirect|gpu|occlusion]\n"
           "    [--capture FILE.png | --benchmark --frames N --warmup N]\n";
    return 1;
}
