#include "live.h"

#include <cmath>
#include <future>
#include <iostream>
#include <thread>

#include "client.h"
#include "common.h"
#include "field.h"
#include "field_probes.h"
#include "live_controls.h"
#include "live_stats.h"
#include "siege/replay.h"
#include "trace_paths.h"
#ifdef ENGINE_TOOLS
#include <cstdio>

#include "engine/overlay.h"
#endif

namespace battlefield {
namespace {
using namespace engine;
using engine::udp::now;
using experiment::number;
struct Options {
    experiment::ClientOptions client;
    unsigned player = 1, buffer = 2, players = 0, ticks = 0;
    std::string trace, capture, metrics;
    double capture_time = 0;
    bool probes         = false;
};

Options parse(int argc, char** argv) {
    Options opt;
    for (int i = 0; i < argc;) {
        if (std::string_view(argv[i]) == "--live-probes") {
            opt.probes = true;
            ++i;
            continue;
        }
        if (i + 1 >= argc) throw std::invalid_argument("missing live argument value");
        const std::string_view key = argv[i], value = argv[i + 1];
        i += 2;
        if (key == "--replay")
            opt.client.replay = value;
        else if (key == "--players")
            opt.players = number(value, 1, siege::max_players);
        else if (key == "--ticks")
            opt.ticks = number(value);
        else if (key == "--player")
            opt.player = number(value, 1, siege::max_players);
        else if (key == "--port")
            opt.client.port = number(value, 1, 65535);
        else if (key == "--lead-ticks")
            opt.client.lead = number(value, 1, siege::wire::input_window - 1);
        else if (key == "--delay-us")
            opt.client.delay = number(value, 0, 30'000);
        else if (key == "--jitter-us")
            opt.client.jitter = number(value, 0, 30'000);
        else if (key == "--buffer-ticks")
            opt.buffer = number(value, 0, 8);
        else if (key == "--frame-trace")
            opt.trace = value;
        else if (key == "--metrics")
            opt.metrics = value;
        else if (key == "--capture")
            opt.capture = value;
        else if (key == "--time") {
            std::size_t used{};
            opt.capture_time = std::stod(std::string(value), &used);
            if (used != value.size() || !std::isfinite(opt.capture_time) || opt.capture_time < 0)
                throw std::invalid_argument("invalid capture time");
        } else
            throw std::invalid_argument("invalid live option " + std::string(key));
    }
    experiment::check_trace_paths({opt.client.replay, opt.trace, opt.capture, opt.metrics});
    if (!opt.client.replay.empty()) {
        if (opt.players || opt.ticks)
            throw std::invalid_argument("--replay already sets --players and --ticks");
        std::ifstream input(opt.client.replay);
        const siege::Replay replay(input);
        opt.players = replay.players();
        opt.ticks   = replay.ticks();
    } else if (!opt.players || !opt.ticks) {
        throw std::invalid_argument("expected --replay or both --players and --ticks");
    }
    if (opt.player > opt.players || opt.capture_time > double(opt.ticks) / siege::tick_rate ||
        (opt.capture.empty() && opt.capture_time > 0))
        throw std::invalid_argument("invalid player or capture time");
    return opt;
}

struct Sample {
    siege::wire::Time time, cutoff, received;
    siege::wire::Tick confirmed, sent, lower;
    double alpha;
    siege::Player predicted, authoritative;
    std::uint64_t corrections, replayed;
    float error;
    bool holding, manual, suspended, show_prediction, smooth;
    std::optional<profile::InstanceStats> instances;
    std::optional<double> gpu;
    siege::wire::Tick metrics_tick;
    uint64_t submission;
};

void save(const std::string& path, const std::vector<Sample>& samples) {
    auto out = experiment::output(path);
    out << "time_us,confirmed,sent,remote_tick,alpha,predicted_x_mm,predicted_z_mm,"
           "authoritative_x_mm,authoritative_z_mm,corrections,last_error_mm,holding,manual,"
           "player,cutoff_us,verified_us,replayed,suspended,show_prediction,smooth,"
           "visible,gpu_ms,metrics_tick\n";
    for (const auto& s : samples) {
        out << s.time << ',' << s.confirmed << ',' << s.sent << ',' << s.lower << ',' << s.alpha
            << ',' << s.predicted.x << ',' << s.predicted.z << ',' << s.authoritative.x << ','
            << s.authoritative.z << ',' << s.corrections << ',' << s.error << ',' << s.holding
            << ',' << s.manual << ',' << s.predicted.id << ',' << s.cutoff << ',' << s.received
            << ',' << s.replayed << ',' << s.suspended << ',' << s.show_prediction << ','
            << s.smooth << ',';
        if (s.instances) out << s.instances->visible;
        out << ',';
        if (s.gpu) out << *s.gpu;
        out << ',' << s.metrics_tick << '\n';
    }
    out.close();
}

Lighting diagnostics(const LiveFrame& frame, const LiveControls& controls, bool manual,
                     const Instance& unit, siege::wire::Time time) {
    sandbox::Style style{.outline_pixels = 1, .fog_density = .004f};
    style.outlines = controls.outlines;
    style.effect   = EffectId{controls.pbr ? 2u : 1u};
    Lighting base;
    base.shadow_extent = 58;
    auto light         = style.apply(base);
    const auto& local  = frame.local;
    const auto& server = frame.latest->players[local.position.id - 1];
    const bool hold    = frame.holding || local.suspended;
    const int flags = controls.predicted | (manual << 1) | (hold << 2) | (!controls.smooth << 3) |
                      (controls.overlay << 4) | (controls.pbr << 5);
    const auto due    = local.confirmed ? siege::wire::cutoff(frame.session, local.confirmed) : 0;
    const float delay = frame.received ? float(frame.received - due) * .001f : 0.f;
    const bool flash =
        frame.corrected && time >= frame.corrected && time - frame.corrected < 300'000;
    light.parameters[0][1] = float(flags);
    light.parameters[6]    = {float(local.confirmed), float(local.sent - local.confirmed), delay,
                           flash ? frame.correction_mm : 0.f};
    light.parameters[7]    = {unit.position.x, unit.position.z, server.x * .001f, server.z * .001f};
    return light;
}
}  // namespace

int run_live(int argc, char** argv) {
    const auto opt = parse(argc, argv);
    LiveStats stats(opt.metrics);
    const bool single = opt.client.replay.empty();
    const std::array programs{
        EffectProgram{SANDBOX_SHADER_DIR "toon.frag.spv", LIVE_SHADER_DIR "live.frag.spv"},
        EffectProgram{{}, LIVE_SHADER_DIR "live.frag.spv"}};
    Engine app;
    if (!app.open(
            960, 540,
            single ? "Breach Live   /   Arrows move  •  Space idle  •  WASD fly  •  F follow"
                   : "Breach Live   /   Arrows move  •  Space auto  •  WASD fly  •  F follow  •  "
                     "P predict  •  I smooth  •  H HUD",
            programs, ASSET_DIR, nullptr, {.probe_rays = opt.probes}))
        return 1;
    const bool profiling = app.enable_profiling();
    if (!profiling) std::cerr << "GPU timing unavailable\n";
    FieldProbes probes(app, opt.probes);
    const Field assets(app);
    std::vector<Instance> units(opt.players);
    auto scene = assets.scene(units);
    std::array models{assets.models[0], assets.models[1], assets.models[(opt.player - 1) % 2]};
    for (auto* draw : {&models.back().near_mesh, &models.back().far_mesh}) {
        draw->material.tint     = {2.5f, 1.75f, .35f};
        draw->material.emission = .4f;
    }
    scene.models = models;
    Camera eye{{3, 4, 8}, -.30f, -.70f};
    LiveControls controls;
#ifdef ENGINE_TOOLS
    Overlay overlay(app);
#endif
    LiveFeed feed(opt.player, opt.ticks);
    std::vector<Sample> samples;
    auto record = [&](const profile::Frame& result) {
        if (!result.completed_submission) return;
        // Pre-session frames have no row. A skipped render has no submission.
        for (auto it = samples.rbegin(); it != samples.rend(); ++it) {
            if (!it->submission || it->submission > result.completed_submission) continue;
            if (it->submission == result.completed_submission) {
                it->gpu       = result.previous_gpu_ms;
                it->instances = result.previous_instances;
            }
            break;
        }
    };
    unsigned rendered = 0, holds = 0, interpolated = 0;
    bool captured = false;
    auto worker   = std::async(std::launch::async, [&] {
        if (single) return experiment::run_player(opt.client, opt.players, opt.ticks, feed);
        return experiment::run_clients(opt.client, &feed);
    });
    struct Cancel {
        LiveFeed& feed;
        ~Cancel() { feed.stop = true; }
    } cancel{feed};
    auto previous = now();
    for (;;) {
        const auto time     = now();
        const float elapsed = float(time - previous) * .000001f;
        Input keys;
        if (!app.poll(keys) || !controls.read(keys, feed, eye, elapsed)) {
            feed.stop = true;
            break;
        }
        previous        = time;
        const bool done = worker.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        auto frame      = feed.frame(time, opt.buffer, controls.smooth);
        if (!frame.lower) {
            if (done) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        frame.sample(units, controls.predicted);
        if (controls.overlay) units[opt.player - 1].model = 2;
        const auto& unit = units[opt.player - 1];
        if (controls.follow)
            eye.position =
                unit.position + Vec3{0, 1, 0} + camera_basis(eye.yaw, eye.pitch).forward * (-8.f);
        auto lighting = diagnostics(frame, controls, feed.manual(), unit, time);
        probes.apply(lighting, eye);
        stats.update(time, frame.session, opt.players);
        const auto before = app.stats();
#ifdef ENGINE_TOOLS
        if (controls.overlay) {
            overlay.begin(keys, elapsed);
            stats.draw(opt.players, before.frame);
            const auto& p = frame.local;
            char info[160];
            std::snprintf(
                info, sizeof(info), "P%u   /   %llu pending\n%llu corrections   /   %llu replayed",
                unsigned(opt.player), static_cast<unsigned long long>(p.sent - p.confirmed),
                static_cast<unsigned long long>(p.corrections),
                static_cast<unsigned long long>(p.replayed));
            DebugView{eye}.label(unit.position + Vec3{0, 2.4f, 0}, info,
                                 IM_COL32(96, 242, 188, 255));
            overlay.end();
        }
#endif
        const bool take = !captured && !opt.capture.empty() && time >= frame.session &&
                          double(time - frame.session) * .000001 >= opt.capture_time;
        if (!app.render(eye, assets.field, {}, lighting, take ? opt.capture.c_str() : nullptr,
                        scene))
            throw std::runtime_error("live frame failed");
        probes.submitted();
        captured |= take;
        const auto after = app.stats();
        if (!opt.trace.empty()) record(after.frame);
        if (time >= frame.session) {
            ++rendered;
            if (frame.holding) ++holds;
            if (frame.upper) ++interpolated;
            if (!opt.trace.empty()) {
                const auto& p = frame.local;
                const auto cutoff =
                    p.confirmed ? siege::wire::cutoff(frame.session, p.confirmed) : 0;
                samples.push_back({time,
                                   cutoff,
                                   frame.received,
                                   p.confirmed,
                                   p.sent,
                                   frame.lower->tick,
                                   frame.alpha,
                                   p.position,
                                   frame.latest->players[opt.player - 1],
                                   p.corrections,
                                   p.replayed,
                                   p.error_mm,
                                   frame.holding,
                                   feed.manual(),
                                   p.suspended,
                                   controls.predicted,
                                   controls.smooth,
                                   {},
                                   {},
                                   stats.latest ? stats.latest->last : 0,
                                   after.submitted != before.submitted ? after.submitted : 0});
            }
        }
        // A long presentation buffer can outlive the worker's final ACK interval.
        // Only drain through the final tick if it actually arrived.
        if (done && (frame.latest->tick != opt.ticks || frame.lower->tick == opt.ticks)) break;
    }
    const int result = worker.get();
    if (!feed.cancelled() && !opt.capture.empty() && !captured)
        throw std::runtime_error("live capture time missed");
    if (!opt.trace.empty()) {
        std::vector<profile::Frame> remaining;
        if (profiling && !app.drain_profiles(remaining))
            throw std::runtime_error("live timing drain failed");
        for (const auto& result : remaining)
            record(result);
        save(opt.trace, samples);
    }
    const auto final = feed.frame(now(), 0, false).local;
    std::cout << "live player=" << opt.player << " frames=" << rendered
              << " interpolated=" << interpolated << " holds=" << holds
              << " confirmed=" << final.confirmed << " corrections=" << final.corrections
              << " replayed=" << final.replayed << " peak_error_mm=" << final.peak_mm
              << " cancelled=" << feed.cancelled() << '\n';
    return result;
}
}  // namespace battlefield
