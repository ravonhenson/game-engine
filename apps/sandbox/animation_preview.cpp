#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string_view>

#include "assets/animation.h"
#include "engine/runtime.h"
#include "styles.h"
#include "viewer.h"

namespace {
using namespace engine;
using runtime::Command;
using runtime::Result;
constexpr unsigned hz    = 60;
constexpr float walk_mps = 1.5f;
constexpr Camera home{{0, 1.23f, 4.62f}, 0, .022f};

float sweep(std::uint64_t tick) {
    constexpr unsigned period = 5 * hz;
    const double phase        = 2 * std::numbers::pi * (tick % period) / period;
    return walk_mps * .5f * float(1 - std::cos(phase));
}

struct Session {
    Engine& app;
    const char* capture;
    assets::Rig rig = assets::load_rig(assets::Catalog(ASSET_DIR), "battlefield/footman.gltf");
    animation::LocomotionSampler motion{rig.clip("idle"), rig.clip("walk"), walk_mps};
    std::array<InstanceModel, 3> models;
    std::array<Instance, 3> units{{{{0, .018f, 1.98f}, .47f, 0, 0},
                                   {{1.45f, .018f, 1.52f}, -1.19f, 1, 1},
                                   {{-1.67f, .018f, .75f}, .60f, 2, 2}}};
    std::vector<Mat4> matrices;
    std::vector<Draw> courtyard;
    Camera camera = home;
    sandbox::Viewer viewer{sandbox::courtyard};
    sandbox::Style style{.outline_pixels = 1.6f, .fog_density = .026f};
    std::uint64_t tick{};
    enum class Mode { sweep, idle, walk };
    Mode mode = Mode::sweep;
    float speed_mps{};
    bool bind = false;

    Session(Engine& app, const char* capture) : app(app), capture(capture) {
        courtyard = app.load_model("windward/courtyard.gltf");
        if (courtyard.empty()) throw std::runtime_error("Missing courtyard");
        const auto coral  = app.load_texture("battlefield/coral.png");
        const auto lagoon = app.load_texture("battlefield/lagoon.png");
        if (!coral.id || !lagoon.id) throw std::runtime_error("Missing infantry colors");
        constexpr std::array names{"battlefield/footman.gltf", "battlefield/guard.gltf",
                                   "battlefield/bearer.gltf"};
        for (size_t i = 0; i < models.size(); ++i) {
            Draw draw{app.load_mesh(names[i]), {i == 1 ? lagoon : coral}, {}};
            if (!draw.mesh.id) throw std::runtime_error("Missing infantry mesh");
            sandbox::outline(draw.material);
            models[i] = {draw, draw, 1.7f, 2, 100};
        }
        matrices.resize(units.size() * rig.skeleton.palette_size());
        if (capture) {
            tick      = 5 * hz / 4;
            speed_mps = sweep(tick);
        }
    }

    Command input(runtime::Elapsed dt) {
        if (capture) return Command::advance;
        if (!viewer.poll(app, camera, std::chrono::duration<float>(dt).count()))
            return Command::quit;
        const auto& keys = viewer.input;
        style.toggle(viewer.actions, sandbox::pbr);
        if (keys.pressed(Key::C)) camera = home;
        if (keys.pressed(Key::Tab)) mode = mode == Mode::idle ? Mode::walk : Mode::idle;
        if (keys.pressed(Key::B)) bind = !bind;
        if (viewer.actions.restart) {
            tick      = 0;
            speed_mps = 0;
            mode      = Mode::sweep;
            return Command::restart;
        }
        if (viewer.actions.step) return Command::single_step;
        return viewer.actions.toggle_pause ? Command::toggle_pause : Command::advance;
    }
    void step() {
        ++tick;
        if (mode == Mode::sweep) {
            speed_mps = sweep(tick);
        } else {
            const float target    = mode == Mode::idle ? 0 : walk_mps;
            constexpr float delta = 2 * walk_mps / hz;
            speed_mps += std::clamp(target - speed_mps, -delta, delta);
        }
    }
    Result present(const runtime::Frame&) {
        const auto stride = rig.skeleton.palette_size();
        for (size_t i = 0; i < units.size(); ++i) {
            const double seconds = double(tick) / hz + i / 3.;
            auto palette         = std::span(matrices).subspan(i * stride, stride);
            if (bind)
                std::ranges::fill(palette, model_matrix(Transform{}));
            else
                motion.sample(speed_mps, seconds, palette);
        }
        const InstanceScene scene{models, units, matrices, static_cast<uint32_t>(stride)};
        const Lighting light{.sun_direction = {-.74f, 1, .53f},
                             .sun_radiance  = {4.6f, 4.08f, 3.55f},
                             .shadow_extent = 7};
        if (!app.render(camera, courtyard, {}, style.apply(light), capture, scene))
            return Result::failed;
        return capture ? Result::complete : Result::next;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const bool capture = argc == 3 && std::string_view(argv[1]) == "--preview";
    if (argc != 1 && !capture)
        throw std::invalid_argument("Usage: animation_preview [--preview file.png]");
    Engine app;
    if (!app.open(capture ? 800 : 1120, capture ? 500 : 700,
                  "Infantry    /    Tab walk or idle    Space pause    F step    B bind pose    R "
                  "restart sweep    C camera    Esc exit",
                  sandbox::programs, ASSET_DIR))
        return 1;
    auto result =
        runtime::run({hz, 6, capture}, [&] { return Session(app, capture ? argv[2] : nullptr); });
    return result == Result::failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
