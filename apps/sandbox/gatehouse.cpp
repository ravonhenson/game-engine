#include <cmath>
#include <filesystem>

#include "benchmark.h"
#include "viewer.h"

using namespace engine;

int main(int argc, char** argv) {
    const bool capture = argc == 3 && std::string_view(argv[1]) == "--capture";
    if (argc > 1 && !capture) {
        std::cerr << "Usage: gatehouse [--capture directory]\n";
        return 2;
    }
    Engine app;
    if (!app.open(
            880, 550,
            "Gatehouse    /    WASD move    •    Drag to look    •    Q/E height    •    Esc exit",
            {}, ASSET_DIR))
        return 1;
    auto scene        = app.load_model("gatehouse/gate.gltf");
    const auto sphere = app.load_mesh("sun.gltf");
    if (scene.size() != 7 || !sphere.id) return 1;

    // Porcelain, copper, brushed gold, steel and glazed blue ceramic.
    const auto white          = scene[1].material.texture;
    const Material finishes[] = {{white, {.82f, .76f, .61f}, 1, 0, 0, .72f},
                                 {white, {.96f, .39f, .18f}, 1, 0, 1, .25f},
                                 {white, {1.f, .63f, .19f}, 1, 0, 1, .38f},
                                 {white, {.62f, .7f, .77f}, 1, 0, 1, .12f},
                                 {white, {.018f, .14f, .38f}, 1, 0, 0, .2f}};
    for (int i = 0; i < 5; i++)
        scene.push_back({sphere, finishes[i], {(i - 2) * 1.78f, 1.25f, 0}, {.67f, .67f, .67f}});

    Camera camera{{0, 2.6f, 7.2f}, 0, .035f};
    Lighting light{{-.85f, 1, .55f}, {5.4f, 4.35f, 3.3f}, .85f, 1};
    if (capture) {
        std::filesystem::create_directories(argv[2]);
        for (std::string_view name :
             {"full", "matte", "no-shadows", "no-environment", "flat-stone"}) {
            auto objects  = scene;
            auto settings = light;
            if (name == "matte")
                for (size_t i = 7; i < objects.size(); ++i) {
                    objects[i].material.metallic  = 0;
                    objects[i].material.roughness = .95f;
                }
            if (name == "no-shadows") settings.shadows = false;
            if (name == "no-environment") settings.environment = 0;
            if (name == "flat-stone") {
                objects[0].material.normal_scale       = 0;
                objects[0].material.occlusion_strength = 0;
            }
            const auto path = std::filesystem::path(argv[2]) / (std::string(name) + ".png");
            std::cout << "Variant: " << name << '\n';
            auto draw = [&](float) { return app.render(camera, objects, {}, settings); };
            if (benchmark::run(app, true, objects.size(), draw)) return 1;
            if (!app.render(camera, objects, {}, settings, path.generic_string().c_str())) return 1;
        }
        return 0;
    }

    sandbox::Viewer viewer(sandbox::gatehouse);
    while (viewer.poll(app, camera)) {
        if (!app.render(camera, scene, {}, light)) return 1;
    }
}
