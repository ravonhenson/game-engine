#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../../tools/render_options.h"
#include "engine/landscape.h"
#include "engine/planet_math.h"
#include "engine/probe_rays.h"
#include "engine/runtime.h"
#include "orbit.h"
#include "panel.h"
#include "walk.h"

namespace {
using namespace engine;
using namespace planet_view;
using runtime::Command;
namespace planet_math = engine::planet;
using planet_math::Landscape;
using runtime::Result;

// The data maps come first, then the planet itself.
constexpr EffectId landscape_effect{View::effect.slot + 1};

// A planet and the picture of it.
struct Place {
    Place(Engine& app, std::unique_ptr<World> next)
        : world(std::move(next)), landscape(app, world->surface, landscape_effect) {}
    std::unique_ptr<World> world;
    Landscape landscape;
};

void add_shelter(planet_math::Edits& snapshot, std::uint64_t id) {
    // A walk-in shelter with an open doorway facing south and two side windows.
    snapshot.blocks.insert(snapshot.blocks.end(), {{id, 0, 1.5, -3, 8, 3.2, .25, .22, .13, .07},
                                                   {id, -2.5, 1.5, 3, 3, 3.2, .25, .75, .58, .37},
                                                   {id, 2.5, 1.5, 3, 3, 3.2, .25, .75, .58, .37},
                                                   {id, 0, 2.75, 3, 2, .7, .25, .34, .16, .06},
                                                   {id, 0, 3.24, 0, 9, .28, 7.2, .12, .21, .24},
                                                   {id, 0, 3.49, 0, 8.4, .22, 6.6, .19, .32, .34}});
    for (double x : {-1.09, 1.09})
        snapshot.blocks.push_back({id, x, 1.15, 3.16, .18, 2.5, .1, .29, .13, .05});
    snapshot.blocks.push_back({id, 0, 2.5, 3.16, 2.5, .2, .1, .29, .13, .05});
    for (double x : {-3.875, 3.875}) {
        for (double z : {-1.9375, 1.9375})
            snapshot.blocks.push_back({id, x, 1.5, z, .25, 3.2, 1.875, .65, .45, .25});
        snapshot.blocks.push_back({id, x, .5, 0, .25, 1.2, 2, .65, .45, .25});
        snapshot.blocks.push_back({id, x, 2.75, 0, .25, .7, 2, .65, .45, .25});
        for (double z : {-3.12, 3.12})
            snapshot.blocks.push_back({id, x, 1.5, z, .32, 3.2, .32, .25, .105, .04});
    }
}

Direction entrance(const planet_math::Planet& planet, Direction center) {
    const auto east = planet_math::normalize(planet_math::cross(
        std::abs(center.y) < .999999 ? Direction{0, 1, 0} : Direction{0, 0, 1}, center));
    return planet_math::normalize(center + planet_math::cross(east, center) *
                                               (10.5 / planet.settings.radius));
}

// Start an unsaved example on dry land for inspection and image tests.
Direction cave_entry(const planet_math::Planet& p) {
    const auto& c = p.caves.back();
    return planet_math::normalize(c.center - c.forward * (10. / p.settings.radius));
}
std::unique_ptr<World> example(const World& world, bool cave) {
    for (int i = 0; i < world.grid.size(); ++i) {
        if (!Walk::allowed(world.planet, i) || world.planet.height[i] < 30 ||
            world.planet.height[i] > 400)
            continue;
        const auto center = world.surface.from_grid(world.grid.cells[i]);
        if (std::abs(center.y) > .9) continue;
        try {
            if (cave)
                return std::make_unique<World>(world.surface.with_cave(center, {0, 1, 0}),
                                               world.grid);
            auto snapshot = world.surface.with_foundation(center, 12);
            add_shelter(snapshot, snapshot.foundations.back().id);
            return std::make_unique<World>(std::move(snapshot), world.grid);
        } catch (const std::invalid_argument&) {
            continue;
        }
    }
    throw std::runtime_error("No dry example site");
}

enum class Viewpoint { normal, hills, coast };

// Inspect real terrain from a low angle. Search on the generated grid, then refine
// the shoreline against the same surface used by the renderer and walking.
void overlook(const World& world, Orbit& orbit, Viewpoint view, bool on_foot) {
    const auto& s    = world.surface;
    const auto& g    = world.grid;
    const auto& p    = world.planet;
    const double r   = s.radius();
    const auto north = [](Direction up) {
        return planet_math::normalize(planet_math::level({0, 1, 0}, up));
    };
    double best = -1e9;
    Direction focus{}, ahead{};
    int candidates = 0;
    for (int i = 0; i < g.size() && candidates < 240; ++i) {
        if (p.sea(i) || p.temperature[i] < 8 || p.biome[i] == planet_math::Biome::lake) continue;
        if (view == Viewpoint::coast) {
            if (p.height[i] > 60) continue;
            for (auto j : g.neighbors[i]) {
                if (j < 0 || !p.sea(j)) continue;
                ++candidates;
                auto land = s.from_grid(g.cells[i]), water = s.from_grid(g.cells[j]);
                auto cell = i;
                if (s.depth(land, cell) > 0 || s.depth(water, cell) < 1) continue;
                for (int k = 0; k < 17; ++k) {
                    const auto mid = planet_math::normalize(land + water);
                    if (s.depth(mid, cell) > 0)
                        water = mid;
                    else
                        land = mid;
                }
                const auto sea     = planet_math::normalize(planet_math::level(water - land, land));
                const auto tangent = planet_math::cross(land, sea);
                auto probe         = [&](double x, double z) {
                    return s.depth(planet_math::normalize(land + (sea * x + tangent * z) * (1 / r)),
                                           cell);
                };
                if (probe(12, 0) < .15 || probe(-12, 0) > -.15) continue;
                const double score = -std::abs(probe(80, 0) - 4) - std::abs(probe(18, 0) - 1) * 3 +
                                     std::clamp(-probe(-100, 100), -6., 10.) +
                                     std::clamp(probe(100, 100), -6., 8.);
                if (score > best) {
                    best  = score;
                    focus = planet_math::normalize(land + sea * ((on_foot ? -12. : 7.) / r));
                    ahead = on_foot ? sea : planet_math::normalize(tangent + sea * .42);
                }
            }
        } else {
            if (p.height[i] < 120 || p.height[i] > 850 || p.rain[i] < 180 ||
                (p.biome[i] != planet_math::Biome::grassland &&
                 p.biome[i] != planet_math::Biome::savanna))
                continue;
            ++candidates;
            const auto up   = s.from_grid(g.cells[i]);
            auto cell       = i;
            const auto base = s.height(up, cell);
            for (auto dir : {north(up), planet_math::cross(north(up), up)}) {
                auto h = [&](double m) {
                    return s.height(planet_math::normalize(up + dir * (m / r)), cell) - base;
                };
                const double score = std::min(80., -h(450)) + .55 * std::min(160., -h(1200)) +
                                     .24 * std::min(450., h(3600)) + .09 * std::min(900., h(7500)) -
                                     std::abs(h(-85)) * 2;
                if (score > best) {
                    best  = score;
                    focus = up;
                    ahead = dir;
                }
            }
        }
    }
    if (best > -1e9)
        orbit.overlook(focus, ahead, view == Viewpoint::coast ? 36. : 175.,
                       view == Viewpoint::coast ? .29 : .16);
}

struct ZoomBenchmark {
    static constexpr int warmup = 30, total = 540;
    int frame = 0, stalled = 0, worstFrame = 0;
    std::vector<double> frames, streaming, waits, acquire, uploads, recording, presents, latency,
        gpu;
    double closest = 140000, lastDistance = 140000;
    double lastStreaming = 0, worst = 0, worstDistance = 0, worstStreaming = 0;
    uint32_t passes = 0, worstPasses = 0;
    uint64_t firstSubmission = 0, completed = 0;
    unsigned overlapped = 0;
    profile::Clock::time_point lastRendered{};
    profile::Frame cpu;
    uint64_t worstSubmission = 0;
    profile::Frame worstResult, longestGpu;

    static void printPasses(const char* label, const profile::Frame& sample) {
        std::cout << label << "   submission " << sample.completed_submission << "\n";
        if (sample.previous_upload_gpu_ms)
            std::cout << "  Upload " << sample.previous_upload_bytes << " bytes   GPU ms "
                      << *sample.previous_upload_gpu_ms << "\n";
        if (sample.previous_before_graph_ms)
            std::cout << "  Before first pass   GPU ms " << *sample.previous_before_graph_ms
                      << "\n";
        for (const auto& p : sample.previous_passes) {
            std::cout << "  " << p.name << "   CPU record ms " << p.record_ms;
            if (p.gpu_ms) std::cout << "   GPU ms " << *p.gpu_ms;
            std::cout << '\n';
        }
    }

    void advance(Orbit& orbit) {
        if (frame > warmup && frame <= 300 && orbit.descending() &&
            orbit.distance() > lastDistance * .999)
            ++stalled;
        lastDistance = orbit.distance();
        closest      = std::min(closest, orbit.distance());
        if (frame == warmup) orbit.zoom(29);
        if (frame == 300) orbit.zoom(-29);
        ++frame;
    }
    void collect(const profile::Frame& result) {
        if (!firstSubmission || result.completed_submission < firstSubmission) return;
        if (result.completed_submission != firstSubmission + completed)
            throw std::runtime_error("Missing or out-of-order zoom sample");
        ++completed;
        if (result.previous_gpu_ms) gpu.push_back(*result.previous_gpu_ms);
        if (!result.previous_passes.empty()) {
            if (result.completed_submission == worstSubmission) worstResult = result;
            if (result.previous_gpu_ms > longestGpu.previous_gpu_ms) longestGpu = result;
        }
    }
    bool finished(Engine& app, double distance) {
        // End-to-end intervals for the same 510 submissions in either scheduling mode.
        const auto now     = profile::Clock::now();
        const auto elapsed = std::chrono::duration<double, std::milli>(now - lastRendered).count();
        lastRendered       = now;
        if (frame <= warmup) return false;
        const auto stats = app.stats();
        if (!firstSubmission) firstSubmission = stats.submitted;
        const auto& sample = stats.frame;
        if (!sample.poll_to_present_ms || stats.submitted != firstSubmission + frames.size())
            throw std::runtime_error("Skipped zoom frame, keep the window visible");
        collect(sample);
        overlapped += sample.outstanding_at_prepare != 0;
        frames.push_back(elapsed);
        streaming.push_back(lastStreaming);
        waits.push_back(sample.fence_ms);
        acquire.push_back(sample.acquire_ms);
        uploads.push_back(sample.upload_record_ms);
        recording.push_back(sample.record_ms);
        presents.push_back(sample.present_ms);
        latency.push_back(*sample.poll_to_present_ms);
        if (elapsed > worst) {
            worst           = elapsed;
            worstDistance   = distance;
            worstStreaming  = lastStreaming;
            worstFrame      = frame;
            worstSubmission = stats.submitted;
            worstPasses     = passes;
            cpu             = sample;
        }
        if (frame != total) return false;
        std::vector<profile::Frame> remaining;
        if (!app.drain_profiles(remaining)) throw std::runtime_error("Zoom timing drain failed");
        for (const auto& result : remaining)
            collect(result);
        if (completed != frames.size() || (!gpu.empty() && gpu.size() != frames.size()))
            throw std::runtime_error("Incomplete zoom benchmark");
        auto report = [](const char* label, std::vector<double>& times) {
            std::sort(times.begin(), times.end());
            auto at = [&](unsigned p) { return times[(times.size() * p + 99) / 100 - 1]; };
            std::cout << label << " ms median " << at(50) << " p95 " << at(95) << " p99 " << at(99)
                      << " worst " << times.back() << " over 33 ms "
                      << std::count_if(times.begin(), times.end(), [](double t) { return t > 33.; })
                      << '\n';
        };
        std::cout << "Closest distance " << closest << " m, stalled descent frames " << stalled
                  << "   samples " << frames.size() << "\n";
        std::cout << "Prior submission pending at preparation " << overlapped << "/"
                  << frames.size() << "\n";
        report("Frame", frames);
        report("Streaming", streaming);
        report("Upload record", uploads);
        report("CPU record", recording);
        report("Slot wait", waits);
        report("Acquire", acquire);
        report("Present", presents);
        report("Poll to present return", latency);
        std::cout << "Renderer allocations " << stats.device_memory.bytes << " bytes live   "
                  << stats.device_memory.peak_bytes << " bytes peak\n"
                  << "Slowest frame " << worstFrame << " at " << worstDistance
                  << " m   shadow passes " << worstPasses << "\nCPU ms   streaming "
                  << worstStreaming << "   slot wait " << cpu.fence_ms << "   acquire "
                  << cpu.acquire_ms << "   upload record " << cpu.upload_record_ms << "   record "
                  << cpu.record_ms << "   submit " << cpu.submit_ms << "   present "
                  << cpu.present_ms << "\n";
        if (cpu.previous_gpu_ms) std::cout << "Reused slot GPU ms " << *cpu.previous_gpu_ms << "\n";
        if (!cpu.previous_passes.empty()) {
            if (worstResult.completed_submission != worstSubmission)
                throw std::runtime_error("Missing pass timings for the slowest zoom frame");
            printPasses("Prior use of the same slot", cpu);
            printPasses("Slowest frame", worstResult);
            if (longestGpu.completed_submission &&
                longestGpu.completed_submission != worstSubmission &&
                longestGpu.completed_submission != cpu.completed_submission)
                printPasses("Longest GPU interval", longestGpu);
            std::cout << "Graph attachments peak " << app.inspect_graph().peak_bytes << " bytes\n";
        }
        if (!gpu.empty()) {
            std::cout << "Slowest frame GPU ms " << gpu[worstFrame - warmup - 1] << "\n";
            report("GPU", gpu);
        }
        return true;
    }
};

struct Session {
    Engine& app;
    const char* capture;
    int seed;
    bool on_foot;  // Start walking as soon as there is a planet
    bool show_shelter, show_cave;
    Viewpoint start_view;
    std::optional<int> walk_cell;
    ZoomBenchmark* benchmark;
    render_tools::RenderOptions aa;
    ProbeSequence probes{app};
    std::optional<Viewer> origin{};
    bool shore_start = false;
    Overlay overlay{app};
    Panel panel{};
    View view{app};
    // Scenic captures need the same coastlines and ridges as interactive sessions.
    Generator generator{capture && start_view == Viewpoint::normal && !walk_cell ? 6 : 8};
    std::unique_ptr<Place> land{}, coming{};  // The planet on screen and the next one
    std::optional<Walk> walk{};               // Refers to the world on screen
    Orbit orbit{};
    Direction sun{};
    double cloud_seconds = 0, water_seconds = 0;
    bool started = false;
    Input keys{};

    void generate() {
        const engine::planet::Settings settings{
            .seed = std::uint64_t(panel.seed), .land = panel.land / 100., .plates = panel.plates};
        generator.start(settings);
    }
    Viewer viewer(double alpha = 1) const {
        return walk ? walk->viewer(alpha) : orbit.viewer(land->world->surface);
    }
    bool data() const { return !walk && panel.layer != Layer::world; }

    Command input(runtime::Elapsed elapsed) {
        if (!app.poll(keys)) return Command::quit;
        if (capture) {
            const auto display = keys.pointer();
            keys               = {};
            keys.pointer({.width = display.width, .height = display.height});
        }
        if (!started) {
            started    = true;
            panel.seed = seed;
            generate();
            while (capture && generator.busy())
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (auto next = generator.take()) {
            if (show_shelter || show_cave) next = example(*next, show_cave);
            if (start_view != Viewpoint::normal) {
                overlook(*next, orbit, start_view, on_foot);
                shore_start = on_foot;
                if (!on_foot) panel.hide();
                start_view = Viewpoint::normal;
            }
            coming = std::make_unique<Place>(app, std::move(next));
        }
        if (coming) prepare();
        const float dt = std::clamp(std::chrono::duration<float>(elapsed).count(), .0001f, .05f);
        if (land && !capture)
            cloud_seconds += std::chrono::duration<double>(elapsed).count() * panel.wind;
        if (land && !capture) water_seconds += std::chrono::duration<double>(elapsed).count();
        if (benchmark && land) benchmark->advance(orbit);
        overlay.begin(keys, dt);
        if (!benchmark && !capture && !overlay.wants_keyboard()) {
            if (keys.pressed(Key::T)) aa.toggle();
            if (keys.pressed(Key::V)) aa.cycleView();
        }
        const auto command = walk ? stroll() : fly(dt);
        if (land) {
            // Uploads may take longer in flight than while walking, where a hitch shows.
            const Landscape::Pace pace{!walk && orbit.descending() ? .35 : 1, walk ? 1. : 2.};
            const auto start = std::chrono::steady_clock::now();
            land->landscape.follow(viewer(), pace);
            if (benchmark) benchmark->lastStreaming = profile::elapsed_ms(start);
        }
        return command;
    }
    // Keep showing the old planet until the new one can be seen.
    void prepare() {
        auto from = orbit;
        if (walk) from.leave(walk->direction(), walk->forward(), walk->pitch(), 0, 0);
        const auto viewer = from.viewer(coming->world->surface);
        if (capture)
            coming->landscape.settle(viewer);
        else
            coming->landscape.follow(viewer, {.milliseconds = 20});
        if (coming->landscape.ready()) arrive();
    }
    void arrive() {
        if (walk) rise(30'000);
        panel.forget();
        view.forget();
        app.reset_history();
        land = std::move(coming);
        sun  = overhead_sun();
        if (data()) view.upload(*land->world, panel.layer);
        if (std::exchange(on_foot, false)) start_on_foot();
    }
    void visit(const planet_math::Planet& planet) {
        panel.layer     = Layer::world;
        const auto& pad = *panel.pad(planet);
        auto target     = pad.center;
        if (std::any_of(planet.blocks.begin(), planet.blocks.end(),
                        [&](const auto& b) { return b.foundation == pad.id; })) {
            target = entrance(planet, pad.center);
            orbit.face_north();
        }
        orbit.fly_to(target);
    }
    void edit(Panel::Edit action, World& world) try {
        constexpr auto slot = "globe.world";
        auto apply          = [&](planet_math::Edits edits) {
            land->landscape.apply(world.surface, world.planet, std::move(edits), viewer());
            panel.refresh(world);
        };
        using enum Panel::Edit;
        switch (action) {
            case level:
                apply(planet_math::plan(world.surface, planet_math::PlacePad{panel.place(), 12}));
                panel.status = "Pad added. Unsaved.";
                break;
            case dig:
                apply(world.surface.dig(panel.place(), {0, 1, 0}));
                panel.status = "Cave dug. Visit cave to enter.";
                break;
            case extend:
            case fill: {
                planet_math::Edits snapshot = world.planet;
                if (action == fill)
                    snapshot.caves.pop_back();
                else
                    snapshot.caves.back().length =
                        std::min(planet_math::cave_limit, snapshot.caves.back().length + 5);
                apply(std::move(snapshot));
                panel.status = action == fill ? "Cave filled. Unsaved." : "Cave extended. Unsaved.";
                break;
            }
            case explore:
                panel.layer = Layer::world;
                orbit.face_north();
                orbit.fly_to(cave_entry(world.planet));
                break;
            case shelter: {
                const auto id = panel.pad(world.planet)->id;
                const bool built =
                    std::any_of(world.planet.blocks.begin(), world.planet.blocks.end(),
                                [&](const auto& b) { return b.foundation == id; });
                if (built)
                    apply(planet_math::plan(world.surface, planet_math::RemoveBuilding{id}));
                else {
                    planet_math::Edits layout;
                    add_shelter(layout, id);
                    apply(planet_math::plan(world.surface,
                                            planet_math::Build{id, std::move(layout.blocks)}));
                }
                panel.status =
                    built ? "Shelter removed. Unsaved." : "Shelter built. Use Visit pad.";
                break;
            }
            case remove: {
                apply(planet_math::plan(world.surface,
                                        planet_math::RemovePad{panel.pad(world.planet)->id}));
                panel.status = "Pad removed. Unsaved.";
                break;
            }
            case save:
                planet_math::save(world.planet, slot);
                panel.status = "Saved globe.world";
                break;
            case load: {
                auto snapshot       = planet_math::load(slot);
                const auto settings = snapshot.settings;
                if (settings.seed > INT_MAX || settings.plates < 4 || settings.plates > 40 ||
                    settings.land < .1 || settings.land > .8)
                    throw std::invalid_argument("Unsupported editor settings");
                generator.restore(std::move(snapshot));
                panel.seed   = int(settings.seed);
                panel.plates = settings.plates;
                panel.land   = float(settings.land * 100);
                panel.status = "Loaded globe.world";
                break;
            }
            case visit: this->visit(world.planet); break;
            case none: break;
        }
    } catch (const std::exception& e) {
        panel.status = e.what();
    }

    Command fly(float dt) {
        if (!overlay.wants_mouse()) {
            const auto left = keys.drag(MouseButton::Left), right = keys.drag(MouseButton::Right);
            orbit.drag(left.x, left.y, std::max(1.f, keys.pointer().height));
            if (!data()) orbit.turn(right.x);
            orbit.zoom(keys.scroll());
        }
        World* world = land ? land->world.get() : nullptr;
        if (world) {
            orbit.advance(dt, world->surface.radius(), land->landscape.detail(),
                          data() ? View::lowest : 0);
            // The sun stays over the shoulder in space, and still for those near the ground.
            const double follow = 10 * dt * fade(orbit.distance(), 1000, 50'000);
            sun = planet_math::normalize(sun + (overhead_sun() - sun) * (1 - std::exp(-follow)));
        }
        const Viewer from   = world ? viewer() : Viewer{{0, 1, 0}, {0, 0, 1}, 0, 1};
        const auto camera   = from.camera(world ? world->surface.radius() : 1);
        const auto request  = panel.update({camera}, keys, from, world, generator, bool(coming));
        const bool keyboard = !overlay.wants_keyboard();
        overlay.end();
        if (request.generate) {
            panel.status.clear();
            generate();
        } else if (world && request.edit != Panel::Edit::none)
            edit(request.edit, *world);
        if (request.walk && request.edit == Panel::Edit::none) {
            orbit.fly_to(Walk::dry_spot(*world, panel.place()));
            panel.layer = Layer::world;
        }
        if (request.repaint && data() && world) view.upload(*world, panel.layer);
        if (world && !generator.busy() && !coming && orbit.down() &&
            Walk::can_land(*world, orbit.focus()))
            walk.emplace(*world, orbit.focus(), orbit.forward(), orbit.level_pitch());
        return keyboard && keys.pressed(Key::Escape) ? Command::quit : Command::advance;
    }
    Direction overhead_sun() const {
        return planet_math::normalize(orbit.focus() * .85 - orbit.east() * .55 +
                                      orbit.north() * .6);
    }
    // The dry cell closest to the middle of the view.
    std::int32_t nearest_land() const {
        const auto front  = orbit.focus();
        const auto& world = *land->world;
        std::int32_t best = -1;
        double score      = -2;
        for (std::int32_t i = 0; i < world.grid.size(); ++i) {
            const double d = planet_math::dot(world.grid.cells[i], front);
            if (d > score && Walk::allowed(world.planet, i)) score = d, best = i;
        }
        return best;
    }
    void start_on_foot() {
        // A saved cell number always refers to the interactive planet grid.
        if (walk_cell && (*walk_cell >= land->world->grid.size() ||
                          !Walk::allowed(land->world->planet, *walk_cell)))
            throw std::invalid_argument("--walk-cell requires a land cell on this planet");
        const auto cell = walk_cell ? *walk_cell : nearest_land();
        if (cell < 0) return;
        const bool cave = std::exchange(show_cave, false);
        if (cave) {
            orbit.face(cave_entry(land->world->planet));
            panel.status = "Example cave. Unsaved.";
        } else if (std::exchange(show_shelter, false)) {
            orbit.face(
                entrance(land->world->planet, land->world->planet.foundations.back().center));
            panel.status = "Example shelter. Unsaved.";
        } else if (std::exchange(shore_start, false)) {
            orbit.face(Walk::dry_spot(*land->world, orbit.focus()));
        } else
            orbit.face(Walk::dry_spot(*land->world, cell));
        sun = overhead_sun();
        walk.emplace(*land->world, orbit.focus(), orbit.forward(),
                     cave        ? -.32f
                     : walk_cell ? -.25f
                                 : orbit.level_pitch());
        walk_cell.reset();
        land->landscape.settle(viewer());
    }
    // Leaves the ground for a place this far above it.
    void rise(double target) {
        orbit.leave(walk->direction(), walk->forward(), walk->pitch(), target, walk->underwater());
        walk.reset();
        if (origin) {
            origin.reset();
            app.reset_history();
        }
    }
    Command stroll() {
        const auto left = keys.drag(MouseButton::Left), right = keys.drag(MouseButton::Right);
        walk->look(left.x + right.x, left.y + right.y);
        walk->steer(keys);
        panel.walking({}, land->world->planet, *walk);
        overlay.end();
        if (keys.pressed(Key::Escape))
            rise(30'000);
        else if (keys.scroll() < 0)
            rise(8);
        return Command::advance;
    }
    void step() {
        if (walk) walk->step();
    }
    Result present(const runtime::Frame& frame) {
        const unsigned warmup = walk && probes.enabled ? 40 : (aa.temporal() ? 16 : 2);
        const bool take       = capture && frame.index == warmup;
        const char* path      = take ? capture : nullptr;
        if (!draw(frame.batch.alpha, path)) return Result::failed;
        return (take || (benchmark && benchmark->finished(app, orbit.distance())))
                   ? Result::complete
                   : Result::next;
    }
    bool draw(double alpha, const char* path) {
        if (!land) return app.render({}, {}, {}, {.shadows = false}, path);
        const auto from       = viewer(alpha);
        const double altitude = planet_math::length(from.position) - land->world->surface.radius();
        // Data appears once the view has risen high enough for it.
        if (data() && altitude > .9 * View::lowest) {
            Lighting lighting;
            aa.apply(lighting);
            return view.render(orbit, altitude, path, lighting);
        }
        // Rotating or translating the world with the eye would invalidate every
        // probe. Keep the walking camera in a small, fixed tangent frame.
        if (walk && probes.enabled &&
            (!origin || planet_math::length(from.position - origin->position) > 128.)) {
            origin = from;
            probes.reset();
            app.reset_history();
        }
        auto frame = land->landscape.frame(from, sun, panel.clouds && !data(), cloud_seconds,
                                           water_seconds, origin ? &*origin : nullptr);
        if (origin) {
            const auto& camera = frame.camera;
            auto focus = camera.position + camera_basis(camera.yaw, camera.pitch).forward * 6.f;
            focus.y    = std::clamp(focus.y, camera.position.y - 1.f, camera.position.y + 1.f);
            probes.apply(frame.lighting, ProbeGrid::around(focus, 1.5f, {10, 8, 10}, 4));
        }
        aa.apply(frame.lighting);
        if (benchmark) benchmark->passes = frame.lighting.shadow_passes();
        if (!app.render(frame.camera, frame.draws, {}, frame.lighting, path)) return false;
        if (origin) probes.submitted();
        return true;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const char* capture = nullptr;
    std::optional<ZoomBenchmark> benchmark;
    RendererOptions renderer;
    render_tools::RenderOptions aa;
    bool gpuTiming = false, graphTiming = false;
    int seed = 37;
    std::optional<int> walk_cell;
    Viewpoint view = Viewpoint::normal;
    bool on_foot = false, show_shelter = false, show_cave = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view key = argv[i];
        if (aa.parse(key, i, argc, argv)) continue;
        if (key == "--preview" && i + 1 < argc)
            capture = argv[++i];
        else if (key == "--seed" && i + 1 < argc)
            seed = std::stoi(argv[++i]);
        else if (key == "--frames-in-flight" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            if (value != "1" && value != "2")
                throw std::invalid_argument("--frames-in-flight must be 1 or 2");
            renderer.frames_in_flight = value == "1" ? 1 : 2;
        } else if (key == "--gpu-timing")
            gpuTiming = true;
        else if (key == "--profile-graph")
            graphTiming = gpuTiming = true;
        else if (key == "--live-probes")
            renderer.probe_rays = true;
        else if (key == "--no-validation")
            renderer.validation = false;
        else if (key == "--zoom-bench")
            benchmark.emplace();
        else if (key == "--coast")
            view = Viewpoint::coast;
        else if (key == "--hills")
            view = Viewpoint::hills;
        else if (key == "--cave")
            show_cave = true;
        else if (key == "--shelter")
            show_shelter = true;
        else if (key == "--walk")
            on_foot = true;
        else if (key == "--walk-cell" && i + 1 < argc) {
            const std::string_view arg = argv[++i];
            int cell{};
            const auto parsed = std::from_chars(arg.data(), arg.data() + arg.size(), cell);
            if (parsed.ec != std::errc{} || parsed.ptr != arg.data() + arg.size() || cell < 0)
                throw std::invalid_argument("Expected a nonnegative cell number");
            walk_cell = cell;
            on_foot   = true;
        } else
            throw std::invalid_argument(
                "Usage: globe [--zoom-bench [--gpu-timing|--profile-graph]] [--no-validation] "
                "[--frames-in-flight "
                "1|2] [--seed N] [--walk | --walk-cell N] [--live-probes] "
                "[--shelter | "
                "--cave | --coast | "
                "--hills] "
                "[--geometry auto|legacy|reference|gpu|hiz|predict] [--aa off|spatial|temporal] "
                "[--taa-view color|motion|rejection|weight] [--scale "
                "0.5..1] [--preview path.png]");
    }
    aa.select(!benchmark && !capture);
    if (benchmark && (capture || on_foot || show_shelter || show_cave || view != Viewpoint::normal))
        throw std::invalid_argument("--zoom-bench requires the standard orbit view");
    if (gpuTiming && !benchmark) throw std::invalid_argument("Timing options require --zoom-bench");
    if (walk_cell && (view != Viewpoint::normal || show_shelter || show_cave))
        throw std::invalid_argument("Choose a single start view");
    if (view != Viewpoint::normal &&
        ((on_foot && view != Viewpoint::coast) || show_shelter || show_cave))
        throw std::invalid_argument("Choose a single start view");
    if (show_shelter && show_cave) throw std::invalid_argument("Choose one example");
    if (seed < 0) throw std::invalid_argument("Expected a seed of zero or more");
    Engine app;
    const auto [sky, ground]     = Landscape::styles();
    const EffectProgram styles[] = {
        {GLOBE_SHADER_DIR "globe.frag.spv", GLOBE_SHADER_DIR "space_resolve.frag.spv"},
        sky,
        ground};
    if (!app.open(1280, 800, "Planet   /   World Editor", styles, nullptr, nullptr, renderer))
        return 1;
    if (renderer.probe_rays)
        std::cerr << (app.stats().ray_queries
                          ? "Live probes enabled on foot (4 levels)\n"
                          : "Ray queries unavailable, using standard lighting\n");
    if (benchmark) {
        const auto detail = graphTiming ? profile::Detail::graph
                            : gpuTiming ? profile::Detail::frame
                                        : profile::Detail::cpu;
        if (!app.enable_profiling(detail)) return 1;
        std::cout << "Zoom benchmark   validation "
                  << (renderer.validation ? "requested" : "not requested") << "   GPU timestamps "
                  << (gpuTiming && app.stats().timestamp_bits ? "on" : "off")
                  << "   frames in flight " << renderer.frames_in_flight << "   AA " << aa.name()
                  << "   scale " << aa.scale << "\n";
    }
    app.minimum_size(760, 520);
    const auto result = runtime::run({60, 3, capture != nullptr}, [&] {
        return Session{
            app,       capture, seed,      on_foot || show_shelter || show_cave, show_shelter,
            show_cave, view,    walk_cell, benchmark ? &*benchmark : nullptr,    aa};
    });
    if (capture) return result == Result::complete ? 0 : 1;
    return result == Result::failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << "globe: " << e.what() << '\n';
    return 1;
}
