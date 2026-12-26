#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string_view>

#include "engine/engine.h"
#include "styles.h"
#include "viewer.h"

using namespace engine;

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (argc != 1 && !(argc == 3 && (mode == "--capture" || mode == "--preview"))) {
        std::cerr << "Usage: zine [--capture directory | --preview file.png]\n";
        return 2;
    }
    Engine app;
    if (!app.open(
            mode == "--preview" ? 640 : 960, mode == "--preview" ? 360 : 540,
            "Breakers • Space pause   /   WASD move   •   Drag to look   •   T shading   •   O "
            "outlines   •   Esc exit",
            sandbox::programs))
        return 1;
    auto scene    = app.load_model(ASSET_DIR "windward/courtyard.gltf");
    auto soldiers = app.load_model(ASSET_DIR "windward/guard.gltf");
    if (scene.empty() || soldiers.empty()) {
        std::cerr << "Unable to load the courtyard or guard glTF in " ASSET_DIR "windward/\n";
        return 1;
    }
    for (auto& part : soldiers) {
        sandbox::outline(part.material);
        scene.push_back(part);
    }
    const std::array parts{
        app.load_model(ASSET_DIR "zine/jacket.gltf"), app.load_model(ASSET_DIR "zine/helmet.gltf"),
        app.load_model(ASSET_DIR "zine/crest.gltf"), app.load_model(ASSET_DIR "zine/shield.gltf"),
        app.load_model(ASSET_DIR "zine/axe.gltf")};
    for (auto& part : parts)
        if (part.empty()) return 1;

    Camera camera{{0, 1.74f, 10.4f}, 0, .055f};
    Lighting light{{-.74f, 1, .53f}};
    sandbox::Style style{.effect = sandbox::zine};
    const auto backdrop = scene.size();
    auto draw           = [&](float seconds, const char* path = nullptr) {
        scene.resize(backdrop);
        for (int i = 0; i < 2; ++i) {
            const float t = seconds + i * .37f, size = i ? .88f : 1.f;
            const Vec3 feet = i ? Vec3{2.47f, 0, 5.6f} : Vec3{-1.52f, 0, 6.65f};
            auto beat       = [t](float fps, float speed) {
                return std::sin(std::floor(t * fps) / fps * speed);
            };
            const float yaw = (i ? -.57f : .39f) + .085f * beat(6, 3);
            const float c = std::cos(yaw), s = std::sin(yaw);
            auto attach = [&](int index, Vec3 offset, float angle, float height = 1.f) {
                auto [x, y, z] = offset;
                for (auto part : parts[index]) {
                    part.yaw      = yaw + angle;
                    part.position = feet + Vec3{x * c + z * s, y, z * c - x * s} * size;
                    part.scale    = Vec3{1, height, 1} * size;
                    sandbox::outline(part.material, float(1 + index + 5 * i));
                    auto& tint = part.material.tint;
                    if (i && tint.x > .9f && tint.y < .05f) tint = {0, .8f, 1};
                    scene.push_back(part);
                }
            };
            // The crest follows the helmet's elevation but snaps to its own rhythm.
            float lift = .049f * beat(6, 6);
            float head = 1.94f + lift + .042f * beat(8, 9);
            float turn = .31f * beat(8, 2.6f);
            attach(0, {}, 0, 1 + lift * .5f);
            attach(1, {0, head, 0}, turn);
            attach(2, {0, head + .73f, 0}, turn + .16f * beat(12, 14), 1 + .18f * beat(12, 9));
            attach(3, {.75f, 1.43f + lift + .07f * beat(4, 5), .73f}, -.22f + .18f * beat(4, 4));
            attach(4, {-.76f, 1.5f + lift + .09f * beat(10, 6), .54f}, .2f + .42f * beat(10, 4));
        }
        return app.render(camera, scene, {}, style.apply(light, seconds), path);
    };
    if (mode == "--preview") return draw(0, argv[2]) ? 0 : 1;
    if (mode == "--capture") {
        std::filesystem::create_directories(argv[2]);
        for (int i = 0; i < 12; ++i) {
            const auto path =
                std::filesystem::path(argv[2]) / ("frame-" + std::to_string(i) + ".png");
            if (!draw(i / 12.f, path.c_str())) return 1;
        }
        return 0;
    }
    float seconds = 0;
    bool paused   = false;
    sandbox::Viewer viewer(sandbox::courtyard);
    while (viewer.poll(app, camera)) {
        if (viewer.actions.toggle_pause) paused = !paused;
        if (!paused) seconds += viewer.elapsed;
        style.toggle(viewer.actions, sandbox::zine);
        if (!draw(seconds)) return 1;
    }
}
