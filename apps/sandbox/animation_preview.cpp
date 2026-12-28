#include <array>
#include <cmath>
#include <iostream>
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
constexpr unsigned hz = 60;
constexpr Camera home{{0, 1.23f, 4.62f}, 0, .022f};

struct Session {
    Engine& app;
    const char* capture;
    assets::Rig rig = assets::load_rig(assets::Catalog(ASSET_DIR), "battlefield/footman.gltf");
    animation::Sampler walk{rig.clip("walk")}, idle{rig.clip("idle")};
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
    bool resting = false, bind = false;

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
        if (capture) tick = 15;
    }

    Command input(runtime::Elapsed dt) {
        if (capture) return Command::advance;
        if (!viewer.poll(app, camera, std::chrono::duration<float>(dt).count()))
            return Command::quit;
        const auto& keys = viewer.input;
        style.toggle(viewer.actions, sandbox::pbr);
        if (keys.pressed(Key::C)) camera = home;
        if (keys.pressed(Key::Tab)) resting = !resting;
        if (keys.pressed(Key::B)) bind = !bind;
        if (viewer.actions.restart) {
            tick = 0;
            return Command::restart;
        }
        if (viewer.actions.step) return Command::single_step;
        return viewer.actions.toggle_pause ? Command::toggle_pause : Command::advance;
    }
    void step() { ++tick; }
    Result present(const runtime::Frame&) {
        const auto stride    = rig.skeleton.palette_size();
        auto& player         = resting ? idle : walk;
        const float duration = rig.clip(resting ? "idle" : "walk").duration();
        for (size_t i = 0; i < units.size(); ++i) {
            const double cycle = double(tick) / hz * (resting ? .47 : 1.) + i * .33;
            auto palette       = std::span(matrices).subspan(i * stride, stride);
            if (bind)
                std::ranges::fill(palette, model_matrix(Transform{}));
            else
                player.sample(float(cycle - std::floor(cycle)) * duration, palette);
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
                  "restart    C camera    Esc exit",
                  sandbox::programs, ASSET_DIR))
        return 1;
    auto result =
        runtime::run({hz, 6, capture}, [&] { return Session(app, capture ? argv[2] : nullptr); });
    return result == Result::failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
