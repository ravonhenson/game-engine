#include <cmath>
#include <filesystem>

#include "benchmark.h"
#include "styles.h"
#include "viewer.h"

using namespace engine;

int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (argc != 1 && !(argc == 3 && (mode == "--capture" || mode == "--preview"))) {
        std::cerr << "Usage: windward [--capture directory | --preview file.png]\n";
        return 2;
    }
    Engine app;
    if (!app.open(mode == "--preview" ? 640 : 960, mode == "--preview" ? 360 : 540,
                  "Windward Gate   /   WASD move   •   Drag to look   •   T shading   •   O "
                  "outlines   •   Esc exit",
                  sandbox::programs, ASSET_DIR))
        return 1;
    auto scene    = app.load_model("windward/courtyard.gltf");
    auto soldiers = app.load_model("windward/guard.gltf");
    if (scene.empty() || soldiers.empty()) {
        std::cerr << "Unable to load the courtyard or guard glTF in " ASSET_DIR "windward/\n";
        return 1;
    }
    for (auto& part : soldiers) {
        sandbox::outline(part.material);
        scene.push_back(part);
    }
    Camera camera{{0, 2.23f, 10.4f}, 0, .097f};
    Lighting light{{-.74f, 1, .53f}, {4.6f, 4.08f, 3.55f}, 1, 1};
    sandbox::Style style{.fog_density = .019f};
    if (mode == "--preview")
        return app.render(camera, scene, {}, style.apply(light), argv[2]) ? 0 : 1;
    if (mode == "--capture") {
        std::filesystem::create_directories(argv[2]);
        for (std::string_view name : {"toon", "pbr", "no-ink", "no-fog"}) {
            auto variant = style;
            if (name == "pbr") variant.effect = sandbox::pbr;
            if (name == "no-ink") variant.outlines = false;
            if (name == "no-fog") variant.fog_density = 0;
            const auto settings = variant.apply(light);
            std::cout << "Variant: " << name << '\n';
            auto draw = [&](float) { return app.render(camera, scene, {}, settings); };
            if (benchmark::run(app, true, scene.size(), draw)) return 1;
            const auto path = std::filesystem::path(argv[2]) / (std::string(name) + ".png");
            if (!app.render(camera, scene, {}, settings, path.generic_string().c_str())) return 1;
        }
        return 0;
    }

    sandbox::Viewer viewer(sandbox::courtyard);
    while (viewer.poll(app, camera)) {
        style.toggle(viewer.actions, sandbox::pbr);
        if (!app.render(camera, scene, {}, style.apply(light))) return 1;
    }
}
