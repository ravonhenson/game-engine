#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include "engine/runtime.h"
#include "island/storage.h"
#include "view.h"
#ifdef ENGINE_TOOLS
#include "tools.h"
#endif

namespace {
using namespace engine;
constexpr Camera home{{14, 25, 25}, -.51f, -.70f};
constexpr FlyCamera flight{.speed              = 9,
                           .fast_speed         = 20,
                           .normalize_diagonal = true,
                           .min                = {-48, .5f, -48},
                           .max                = {48, 56, 48}};

void navigate(Camera& camera, const Input& input, float dt, bool look) {
    if (input.pressed(Key::C)) camera = home;
    const auto drag = look ? input.drag(MouseButton::Right) : Drag{};
    flight.move(camera,
                {.forward = AxisBinding{Key::W, Key::S}.read(input),
                 .right   = AxisBinding{Key::D, Key::A}.read(input),
                 .up      = AxisBinding{Key::E, Key::Q}.read(input),
                 .look_x  = drag.x,
                 .look_y  = drag.y,
                 .fast    = input.held(Key::Shift)},
                dt);
}
using runtime::Command;
using runtime::Result;

struct Document {
    island::World world;
    const char* path;
    explicit Document(const char* file, bool load) : path(file) {
        if (load && std::filesystem::exists(path) && !island::load(world, path))
            throw std::runtime_error("Invalid world file. The original was left untouched.");
#ifdef ENGINE_TOOLS
        attempted = world.revision();
#endif
    }
#ifdef ENGINE_TOOLS
    std::uint64_t attempted{};
    island::SaveStatus status = island::SaveStatus::clean;
    void save() {
        attempted = world.revision();
        status = island::save(world, path) ? island::SaveStatus::saved : island::SaveStatus::failed;
    }
    void autosave(bool requested, bool dragging) {
        if (attempted != world.revision()) status = island::SaveStatus::editing;
        if (requested || (status == island::SaveStatus::editing && !dragging)) save();
    }
    void finish() {
        if (attempted != world.revision() || status == island::SaveStatus::failed ||
            !std::filesystem::exists(path))
            save();
        if (status == island::SaveStatus::failed) throw std::runtime_error("Failed to save world");
    }
#endif
};

struct Session {
    Engine& app;
    Document& document;
    const char* capture;
    island::View view{app};
#ifdef ENGINE_TOOLS
    Overlay overlay{app};
    island::Tools tools{document.world};
#endif
    Camera camera = home;
    Input keys{};

    Command input(runtime::Elapsed elapsed) {
        if (!app.poll(keys)) return Command::quit;
        if (capture) {
            // Keep the drawable size and ignore live input during scripted frames.
            const auto display = keys.pointer();
            keys               = {};
            keys.pointer({.width = display.width, .height = display.height});
        }
        const float dt =
            capture ? 1.f / island::World::tick_rate
                    : std::clamp(std::chrono::duration<float>(elapsed).count(), .0001f, .05f);
        bool keyboard = true, look = true;
#ifdef ENGINE_TOOLS
        overlay.begin(keys, dt);
        keyboard = !overlay.wants_keyboard();
        look     = !overlay.wants_mouse();
#endif
        if (!capture && keyboard) navigate(camera, keys, dt, look);
#ifdef ENGINE_TOOLS
        const bool requested = tools.update({camera}, keys, dt, document.status);
        overlay.end();
        if (!capture) document.autosave(requested, keys.held(MouseButton::Left));
#endif
        if (keyboard && keys.pressed(Key::Escape)) return Command::quit;
        if (keyboard && keys.pressed(Key::F)) return Command::single_step;
        if (keyboard && keys.pressed(Key::Space)) return Command::toggle_pause;
        return Command::advance;
    }

    void step() { document.world.step(); }

    Result present(const runtime::Frame& frame) {
        const auto snapshot = document.world.snapshot();
        const float seconds =
            float((double(snapshot->tick) + frame.batch.alpha) / island::World::tick_rate);
        const bool take = capture && frame.index == 2;
        if (!view.render(*snapshot, camera, seconds, take ? capture : nullptr))
            return Result::failed;
        return take ? Result::complete : Result::next;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const char* capture = nullptr;
    const char* file    = nullptr;
    for (int i = 1; i < argc; ++i) {
        std::string_view key = argv[i];
        if (key == "--preview" && i + 1 < argc)
            capture = argv[++i];
        else if (key == "--world" && i + 1 < argc)
            file = argv[++i];
        else
            throw std::invalid_argument("Usage: world [--world path.world] [--preview path.png]");
    }
    const bool load_map = file || !capture;
    if (!file) file = "island.world";
    Document document(file, load_map);
    if (capture &&
        (std::filesystem::weakly_canonical(file) == std::filesystem::weakly_canonical(capture) ||
         (std::filesystem::exists(file) && std::filesystem::exists(capture) &&
          std::filesystem::equivalent(file, capture))))
        throw std::invalid_argument("Use separate world and preview paths");
    Engine app;
    const EffectProgram style{ISLAND_SHADER_DIR "terrain.frag.spv",
                              ISLAND_SHADER_DIR "sea_resolve.frag.spv"};
#ifdef ENGINE_TOOLS
    constexpr auto title =
        "Island   /   Tab tools    Space pause    F step    C reset camera    Esc exit";
#else
    constexpr auto title = "Island   /   Space pause    F step    C reset camera    Esc exit";
#endif
    if (!app.open(1280, 760, title, {&style, 1}, ASSET_DIR)) return 1;
    if (capture) {
        constexpr unsigned preview_ticks = 75;
        while (document.world.tick() < preview_ticks)
            document.world.step();
    }
    const auto result = runtime::run({island::World::tick_rate, 3, capture != nullptr},
                                     [&] { return Session{app, document, capture}; });
    if (capture) return result == Result::complete ? 0 : 1;
#ifdef ENGINE_TOOLS
    document.finish();
#endif
    return result == Result::failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
