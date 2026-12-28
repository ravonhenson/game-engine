#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "engine/runtime.h"
#include "impact/world.h"
#include "styles.h"
#include "viewer.h"
#ifdef ENGINE_TOOLS
#include "engine/overlay.h"
#endif

namespace {
using namespace engine;
using runtime::Command;
using runtime::Result;

Vec3 tint(const impact::Piece& piece) {
    using enum impact::Kind;
    constexpr Vec3 slate{.045f, .105f, .18f}, gold{1.f, .58f, .12f}, cream{.98f, .79f, .49f};
    switch (piece.kind) {
        case floor: return {.23f, .37f, .4f};
        case pier: return slate;
        case footing: return {.1f, .24f, .32f};
        case inset: return {.02f, .47f, .48f};
        case trim: return gold;
        case coping: return cream;
        case projectile: return {1.f, .105f, .025f};
        case masonry:
            if (piece.row == 5) return gold;
            if (piece.row == 0 || piece.row == 6) return slate;
            return cream * (.78f + .1f * ((piece.column + piece.row) % 3));
    }
    throw std::logic_error("Unknown wall piece");
}

class View {
public:
    explicit View(Engine& app)
        : block_(app.load_mesh("block.gltf")),
          sphere_(app.load_mesh("sun.gltf")),
          stone_(app.load_texture("stone.png")),
          tile_(app.load_texture("tile.png")) {
        if (!block_.id || !sphere_.id || !stone_.id || !tile_.id)
            throw std::runtime_error("Missing Impact assets");
    }
    std::span<const Draw> extract(const impact::Snapshot& frame) {
        draws_.clear();
        draws_.reserve(frame.objects.size());
        for (const auto& [piece, pose] : frame.objects) {
            Draw draw{};
            draw.position      = pose.position;
            draw.rotation      = pose.rotation;
            draw.material.tint = tint(piece);
            if (const auto* box = std::get_if<physics::Box>(&piece.shape)) {
                draw.mesh  = block_;
                draw.scale = box->half_extents * 2;
            } else {
                const auto r           = std::get<physics::Sphere>(piece.shape).radius;
                draw.mesh              = sphere_;
                draw.scale             = {r, r, r};
                draw.material.emission = .6f;
            }
            if (piece.kind == impact::Kind::floor) {
                draw.material.texture = tile_;
                draw.material.tiling  = 12;
            } else {
                draw.material.texture = stone_;
                sandbox::outline(draw.material);
            }
            draws_.push_back(draw);
        }
        return draws_;
    }

private:
    Mesh block_, sphere_;
    Texture stone_, tile_;
    std::vector<Draw> draws_;
};

struct Session {
    Engine& app;
    const char* capture;
    impact::World world;
    View view{app};
    Camera camera{{-5.1f, 4.5f, 8.8f}, .48f, -.28f};
    sandbox::Style style;
    sandbox::Viewer viewer{sandbox::courtyard};
#ifdef ENGINE_TOOLS
    Overlay overlay{app};
    bool show_bounds = false;
#endif
    Session(Engine& app, const char* capture) : app(app), capture(capture) {
        if (capture)
            while (world.tick() < 43)
                world.step();
    }
    Command input(runtime::Elapsed elapsed) {
        if (capture) return Command::advance;
        if (!viewer.poll(app, camera, std::chrono::duration<float>(elapsed).count()))
            return Command::quit;
        const auto& actions = viewer.actions;
        style.toggle(actions, sandbox::pbr);
#ifdef ENGINE_TOOLS
        if (actions.toggle_bounds) show_bounds = !show_bounds;
#endif
        if (actions.restart) {
            world.restart();
            return Command::restart;
        }
        if (actions.step) return Command::single_step;
        return actions.toggle_pause ? Command::toggle_pause : Command::advance;
    }
    void step() { world.step(); }
    Result present(const runtime::Frame&) {
        const auto snapshot = world.snapshot();
        const auto draws    = view.extract(*snapshot);
#ifdef ENGINE_TOOLS
        if (show_bounds) {
            overlay.begin(viewer.input, viewer.elapsed);
            const DebugView debug{camera};
            for (const auto& [piece, pose] : snapshot->objects) {
                if (const auto* sphere = std::get_if<physics::Sphere>(&piece.shape))
                    debug.sphere(pose.position, sphere->radius, IM_COL32(255, 192, 32, 255));
                else {
                    const auto size = std::get<physics::Box>(piece.shape).half_extents * 2;
                    debug.box(model_matrix({pose.position, pose.rotation, size}),
                              IM_COL32(28, 241, 185, 205));
                }
            }
            overlay.end();
        }
#endif
        const Lighting lighting{.sun_direction = {-.65f, 1, .55f}, .shadow_extent = 12};
        if (!app.render(camera, draws, {}, style.apply(lighting), capture)) return Result::failed;
        return capture ? Result::complete : Result::next;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const bool preview = argc == 3 && std::string_view(argv[1]) == "--preview";
    if (argc != 1 && !preview) {
        std::cerr << "Usage: impact [--preview file.png]\n";
        return 2;
    }
    Engine app;
    if (!app.open(preview ? 720 : 1080, preview ? 432 : 648,
                  "Impact   /   Space play or pause   •   F step   •   R replay   •   WASD move   "
                  "•   Drag to look   •   Esc exit",
                  sandbox::programs, ASSET_DIR))
        return 1;
    const auto result = runtime::run({impact::tick_rate, 6, true},
                                     [&] { return Session(app, preview ? argv[2] : nullptr); });
    return result == Result::failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
