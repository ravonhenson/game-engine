#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <vector>

#include "benchmark.h"
#include "engine/engine.h"

using namespace engine;

namespace {
void move(Camera& eye, Input input, float dt) {
    eye.yaw += input.lookX * .004f;
    eye.pitch = std::clamp(eye.pitch - input.lookY * .004f, -1.5f, 1.5f);
    const float speed =
        (input.fast ? 6.f : 2.8f) * dt / std::max(1.f, std::hypot(input.forward, input.right));
    const auto basis = camera_basis(eye.yaw);
    auto& p          = eye.position;
    p                = p + (basis.right * input.right + basis.forward * input.forward) * speed;
    p.x              = std::clamp(p.x, -5.7f, 5.7f);
    p.z              = std::clamp(p.z, -7.7f, 7.7f);
    p.y              = std::clamp(p.y + speed * input.up, .45f, 6.5f);
}
}  // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (argc > 1 && mode != "--profile" && mode != "--baseline") {
        std::cerr << "Usage: playground [--profile|--baseline]\n";
        return 2;
    }
    Engine app;
    if (!app.open(
            1100, 720,
            "Orrery    /    WASD move    •    Drag to look    •    Q/E height    •    Esc exit"))
        return 1;
    const auto block  = app.load_mesh(ASSET_DIR "block.gltf");
    const auto ring   = app.load_mesh(ASSET_DIR "orbit.gltf");
    const auto sphere = app.load_mesh(ASSET_DIR "sun.gltf");
    const auto stone  = app.load_texture(ASSET_DIR "stone.png");
    const auto tile   = app.load_texture(ASSET_DIR "tile.png");
    if (!block.id || !ring.id || !sphere.id || !stone.id || !tile.id) {
        std::cerr << "Unable to load observatory assets\n";
        return 1;
    }

    const Material blue{stone, {.028f, .095f, .16f}};
    const Material slate{stone, {.045f, .052f, .08f}};
    const Material gold{stone, {1, .52f, .14f}};
    const Material ivory{stone, {.9f, .74f, .55f}};
    const Material light{stone, {1, .52f, .18f}, 1, 2};
    const Material jade{stone, {.05f, .7f, .65f}, 1, .5f};
    std::vector<Draw> draws;
    auto box = [&](Material m, Vec3 pos, Vec3 scale) { draws.push_back({block, m, pos, scale}); };

    box({tile, {.42f, .47f, .52f}, 10}, {0, -.1f, 0}, {12, .2f, 16});
    box(slate, {0, 7.1f, 0}, {12, .2f, 16});
    for (float side : {-1.f, 1.f}) {
        box(blue, {side * 6.1f, 3.5f, 0}, {.2f, 7, 16});
        box(blue, {0, 3.5f, side * 8.1f}, {12, 7, .2f});
        box(gold, {side * 5.97f, .24f, 0}, {.05f, .06f, 16});
        box(light, {side * 5.93f, 6.45f, 0}, {.1f, .045f, 16});
        for (float z : {-6.f, -2.f, 2.f, 6.f}) {
            const float x = side * 4.5f;
            box(slate, {x, 3.5f, z}, {.8f, 7, .8f});
            box(ivory, {x, 3.45f, z}, {.84f, 5.6f, .84f});
            box(light, {x, 3.45f, z + .43f}, {.08f, 4.8f, .03f});
            box(gold, {x, .64f, z}, {1, .14f, 1});
            box(gold, {x, 6.25f, z}, {1, .14f, 1});
            box(slate, {x, .25f, z}, {1.15f, .5f, 1.15f});
            if (side < 0) box(slate, {0, 6.8f, z}, {12, .4f, .46f});
        }
        for (int i = 0; i < 9; i++) {
            float height = 6.2f - .38f * i;
            box(i % 3 == 0 ? gold : slate, {side * (2 + .4f * i), height / 2, -7.85f},
                {.18f, height, .28f});
        }
    }

    // A stepped pedestal and illuminated concentric orbits.
    box(slate, {0, .12f, -1}, {4, .24f, 4});
    box(gold, {0, .25f, -1}, {3.5f, .04f, 3.5f});
    box(blue, {0, .43f, -1}, {3.4f, .32f, 3.4f});
    box(light, {0, .61f, -1}, {2.8f, .04f, 2.8f});
    box(slate, {0, .71f, -1}, {2.7f, .16f, 2.7f});
    const Vec3 center{0, 2.55f, -1};
    draws.push_back({sphere, {stone, {1, .38f, .06f}, 1, 2.2f}, center, {.57f, .57f, .57f}});
    draws.push_back({ring, gold, center, {1.64f, 1.64f, 1.64f}});
    const auto innerOrbit = draws.size();
    draws.push_back({ring, jade, center, {1.32f, 1.32f, 1.32f}});
    draws.push_back({ring, ivory, center, {1, 1, 1}});
    draws.push_back({sphere, jade, center, {.18f, .18f, .18f}});

    Camera eye{{0, 2.15f, 5.4f}, 0, .055f};
    auto update = [&](float t) {
        draws[innerOrbit].yaw     = .8f + t * .52f;
        draws[innerOrbit + 1].yaw = -.65f - t * .8f;
        draws.back().position     = {1.64f * std::cos(t), center.y + 1.64f * std::sin(t), center.z};
        return app.render(eye, draws, {center, {14, 6, 1.8f}});
    };
    if (!mode.empty()) return benchmark::run(app, mode == "--profile", draws.size(), update);
    using Clock   = profile::Clock;
    auto previous = Clock::now();
    float t       = 0;
    Input input;
    while (app.poll(input)) {
        auto now       = Clock::now();
        const float dt = std::min(.05f, std::chrono::duration<float>(now - previous).count());
        previous       = now;
        move(eye, input, dt);
        t += dt;
        if (!update(t)) return 1;
    }
}
