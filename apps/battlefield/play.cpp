#include "play.h"

#include <deque>
#include <filesystem>
#include <iostream>

#include "cli_number.h"
#include "engine/runtime.h"
#include "field_probes.h"
#include "melee.h"
#include "play_controls.h"
#include "trace_paths.h"
#ifdef ENGINE_TOOLS
#include "match_hud.h"
#include "study.h"
#endif

namespace battlefield {
namespace {
using namespace engine;
using runtime::Command;
using runtime::Result;
using siege::Match;
struct Options {
    unsigned players = 256;
    bool demo        = false;
    bool probes      = false;
    bool cascades    = true;
    std::string capture, frames, study;
    std::optional<unsigned> tick;
};

Options parse(int argc, char** argv) {
    Options opt;
    for (int i = 0; i < argc; ++i) {
        std::string_view key = argv[i];
        if (key == "--live-probes") {
            opt.probes = true;
            continue;
        }
        if (key == "--demo") {
            opt.demo = true;
            continue;
        }
        if (key == "--single-shadow") {
            opt.cascades = false;
            continue;
        }
        if (++i == argc || !*argv[i]) throw std::invalid_argument("missing play argument");
        if (key == "--players")
            opt.players = experiment::number(argv[i], 2, Match::limit);
        else if (key == "--tick")
            opt.tick = experiment::number(argv[i], 0, Match::duration);
        else if (key == "--capture")
            opt.capture = argv[i];
        else if (key == "--frames")
            opt.frames = argv[i];
        else if (key == "--study")
            opt.study = argv[i];
        else
            throw std::invalid_argument("unknown play option " + std::string(key));
    }
    if (opt.players % 2) throw std::invalid_argument("expected an even roster");
    experiment::check_trace_paths({opt.study, opt.capture});
    if (!opt.study.empty() && !opt.demo) throw std::invalid_argument("--study requires --demo");
#ifndef ENGINE_TOOLS
    if (!opt.study.empty())
        throw std::invalid_argument("rebuild with ENGINE_BUILD_TOOLS for study overlays");
#endif
    if (opt.tick.has_value() != !opt.capture.empty() ||
        (!opt.frames.empty() && (!opt.demo || opt.tick)))
        throw std::invalid_argument("use --capture with --tick, or --demo with --frames");
    return opt;
}

// A fixed camera path and a scripted captain make every capture indexable
// by simulation tick, independent of refresh rate or image encoding time.
Camera flyover(float t, bool chart) {
    if (chart) {
        const float phase = (t - 15) / 15;
        const Vec3 eye{-7 + phase * 8, 5.2f + phase * 3, -13 + phase * 4};
        return {eye, std::atan2(-eye.x, eye.z) - .38f, -.16f - .38f * phase};
    }
    Vec3 eye;
    const float phase = std::fmod(t, 15.f);
    if (phase < 5)
        eye = {-5.4f + phase * 1.2f, 4.1f + phase * .28f, -15.f + phase * 1.6f};
    else if (phase < 10)
        eye = {5.2f - (phase - 5) * 1.6f, 4.3f - .36f * (phase - 5), 9.7f - (phase - 5) * .94f};
    else
        eye = {-(phase - 10) * 2.6f, 8.f + (phase - 10) * 3.5f, -6.f - (phase - 10) * 1.6f};
    return {eye, std::atan2(-eye.x, eye.z),
            std::atan2((phase < 5 ? 2.9f : 1.1f) - eye.y, std::hypot(eye.x, eye.z))};
}

struct Session {
    Engine& app;
    const Options& opt;
    Melee melee{app};
    FieldProbes probes{app, opt.probes};
    std::optional<Match> match;
    std::shared_ptr<const siege::Round> previous, current;
    std::vector<Instance> units;
    Camera eye{};
    FlyCamera flight{.speed              = 6,
                     .fast_speed         = 18,
                     .normalize_diagonal = true,
                     .min                = {-55, .5f, -55},
                     .max                = {55, 55, 55}};
    Input keys;
    PlayControls controls;
    bool hud = true, paused = false;
    std::vector<double> gpu;
    std::deque<uint64_t> measured;
    std::uint64_t dropped = 0;
#ifdef ENGINE_TOOLS
    Overlay overlay{app};
    std::optional<Study> study;
#endif

    Session(Engine& app, const Options& opt) : app(app), opt(opt), units(opt.players) {
#ifdef ENGINE_TOOLS
        if (!opt.study.empty()) study.emplace(opt.study);
#endif
        reset();
        // Present the initial state before starting the fixed-step clock. First
        // use may build graphics pipelines and upload font textures.
        if (!opt.tick && opt.frames.empty()) {
            if (!app.poll(keys) || !draw(1., 1.f / siege::tick_rate))
                throw std::runtime_error("could not present the initial match");
        }
    }
    void reset() {
        probes.reset();
        match.emplace(opt.players);
        previous = current = match->snapshot();
        controls           = {};
        gpu.clear();
        measured.clear();
        dropped = 0;
    }
    Command input(runtime::Elapsed dt) {
        if (!app.poll(keys) || keys.pressed(Key::Escape)) return Command::quit;
        if (keys.pressed(Key::R)) {
            reset();
            return Command::restart;
        }
        if (keys.pressed(Key::H)) hud = !hud;
        if (!opt.demo) {
            controls.read(keys);
            if (controls.spectator)
                flight.move(eye, sandbox::Bindings{}.read(keys).motion,
                            sandbox::movement_step(std::chrono::duration<float>(dt).count()));
        }
        if (keys.pressed(Key::P) && current->movement->tick < Match::duration)
            return Command::toggle_pause;
        return Command::advance;
    }
    void step() {
        if (current->movement->tick == Match::duration) return;
        std::optional<siege::Order> order;
        if (opt.demo || opt.tick) {
            const auto t = current->movement->tick % (6 * siege::tick_rate);
            order        = {t < 100 ? 0 : t < 175 ? 1 : -1, t < 110 ? 1 : t < 160 ? -1 : 0, true};
        } else
            order = controls.command(keys);
        previous = current;
        if (!match->step(order)) throw std::logic_error("invalid captain order");
        current = match->snapshot();
    }
    bool draw(double alpha, float elapsed, const char* path = nullptr) {
        const float seconds = float(current->movement->tick) / siege::tick_rate;
        melee.sample(*current, *previous, alpha, units, seconds);
        const bool chart = seconds >= 15 && !opt.study.empty();
        if (opt.demo)
            eye = flyover(seconds, chart);
        else if (!controls.spectator) {
            const auto hero  = units.front().position;
            const float rise = std::clamp(hero.z / 4.f, 0.f, 1.f);
            eye              = {hero + Vec3{0, 5.5f + rise * 3.5f, -6.3f + rise * 4.f},
                                std::numbers::pi_v<float>, -.52f - rise * .73f};
        }
        Lighting light{{.405f, .264f, 1}, {6.8f, 3.35f, 1.45f}};
        light.shadow_extent    = 58;
        light.cascaded_shadows = opt.cascades;
        auto lighting =
            sandbox::Style{.outline_pixels = 1, .fog_density = .004f}.apply(light, seconds);
        const auto p           = Field::brazier;
        lighting.parameters[6] = {p.x, p.y, p.z, 0};
#ifdef ENGINE_TOOLS
        if (hud) {
            overlay.begin(keys, elapsed);
            if (chart && !paused)
                study->draw(seconds - 15, opt.players);
            else
                match_hud(*current, eye, units.front(), controls.spectator, opt.demo, paused);
            overlay.end();
        }
#else
        (void)elapsed;
#endif
        probes.apply(lighting, eye);
        if (!app.render(eye, melee.draws, {}, lighting, path, melee.field.scene(units)))
            return false;
        probes.submitted();
        return true;
    }
    void record(const profile::Frame& result) {
        // Initial, paused and pre-restart work can finish during a measured frame.
        if (measured.empty() || measured.front() != result.completed_submission) return;
        if (result.previous_gpu_ms) gpu.push_back(*result.previous_gpu_ms);
        measured.pop_front();
    }
    Result present(const runtime::Frame& frame) {
        paused           = frame.batch.paused;
        const bool ended = current->movement->tick == Match::duration;
        if (!draw(paused || ended ? 1. : frame.batch.alpha,
                  std::chrono::duration<float>(frame.elapsed).count()))
            return Result::failed;
        if (opt.demo) {
            const auto stats = app.stats();
            record(stats.frame);
            if (!paused && stats.frame.poll_to_present_ms) measured.push_back(stats.submitted);
        }
        if (opt.demo && !paused) {
            dropped += frame.batch.dropped;
            if (frame.batch.dropped)
                std::cerr << "catch-up frame=" << frame.index << " tick=" << current->movement->tick
                          << " elapsed_ms="
                          << std::chrono::duration<double, std::milli>(frame.elapsed).count()
                          << " dropped=" << frame.batch.dropped << '\n';
            if (ended) {
                std::vector<profile::Frame> remaining;
                if (app.drain_profiles(remaining))
                    for (const auto& result : remaining)
                        record(result);
                std::cout << "melee fighters=" << opt.players << " dropped_ticks=" << dropped
                          << " gpu_samples=" << gpu.size();
                if (!gpu.empty()) {
                    std::ranges::sort(gpu);
                    std::cout << " gpu_p50_ms=" << gpu[(gpu.size() - 1) / 2]
                              << " gpu_p99_ms=" << gpu[gpu.size() - 1 - gpu.size() / 100];
                }
                std::cout << '\n';
            }
        }
        return ended && opt.demo ? Result::complete : Result::next;
    }
    int capture() {
        if (!opt.frames.empty() && !std::filesystem::create_directories(opt.frames))
            throw std::invalid_argument("expected a new frame directory");
        const auto last = opt.tick.value_or(Match::duration - 2);
        for (unsigned tick = opt.tick.value_or(0); tick <= last; tick += 2) {
            if (!app.poll(keys) || keys.pressed(Key::Escape)) return 1;
            while (current->movement->tick < tick)
                step();
            std::string path = opt.capture;
            if (!opt.tick)
                path = (std::filesystem::path(opt.frames) / (std::to_string(tick / 2) + ".png"))
                           .string();
            if (probes.enabled && probes.request.settings.pass == 0)
                for (int warm = 0; warm < 40; ++warm)
                    if (!draw(1., 1.f / 30)) return 1;
            if (!draw(1., 1.f / 30, path.c_str())) return 1;
        }
        std::cout << "melee tick=" << last << " fighters=" << opt.players
                  << " coral=" << current->score[0] << " lagoon=" << current->score[1] << '\n';
        return 0;
    }
};
}  // namespace

int run_play(int argc, char** argv) {
    const auto opt = parse(argc, argv);
    Engine app;
    const std::array programs{
        EffectProgram{LIVE_SHADER_DIR "dusk.frag.spv", LIVE_SHADER_DIR "dusk_resolve.frag.spv"}};
    if (!app.open(800, 450,
                  "Cinder Gate   /   WASD move   /   Hold Space to strike   /   F spectate   /   R "
                  "restart   /   Esc exit",
                  programs, ASSET_DIR, nullptr, {.probe_rays = opt.probes}))
        return 1;
    if (opt.tick || !opt.frames.empty()) return Session(app, opt).capture();
    if (opt.demo && !app.enable_profiling()) std::cerr << "GPU timing unavailable\n";
    const auto result = runtime::run({siege::tick_rate, 6}, [&] { return Session(app, opt); });
    return result == Result::failed;
}
}  // namespace battlefield
