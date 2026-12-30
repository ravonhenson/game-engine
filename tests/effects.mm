#include <array>
#include <iostream>

#include "engine/engine.h"
#include "platform/platform.h"

namespace {
// This application uses its own shaders and no sandbox style definitions.
constexpr engine::EffectId flat{1}, swap{2};
constexpr auto capture = EFFECT_DIR "result.png";

bool checkColors(int center, int background) {
    platform::Pixels image;
    if (!platform::load_image(capture, image) || !image.width || !image.height) return false;
    auto primary = [&](uint32_t x, uint32_t y, int channel) {
        const auto* p = &image.rgba[4 * (image.width * y + x)];
        return p[channel] > 245 && p[(channel + 1) % 3] < 10 && p[(channel + 2) % 3] < 10;
    };
    return primary(image.width / 2, image.height / 2, center) && primary(0, 0, background);
}

bool checkEffects() {
    using namespace engine;
    Engine app;
    // Packed output needs a matched surface and resolve. Empty entries are invalid.
    const std::array incomplete{EffectProgram{EFFECT_DIR "flat.frag.spv", {}, true}};
    if (app.open(320, 240, "Incomplete", incomplete) ||
        app.open(320, 240, "Empty", std::array{EffectProgram{}}))
        return false;
    const std::array missing{EffectProgram{EFFECT_DIR "flat.frag.spv", EFFECT_DIR "missing.spv"}};
    if (app.open(320, 240, "Missing shader", missing)) return false;
    const std::array programs{
        EffectProgram{EFFECT_DIR "flat.frag.spv", {}},
        EffectProgram{{}, EFFECT_DIR "swap.frag.spv"},
    };
    if (!app.open(320, 240, "Application effects", programs)) return false;
    // Two surface pairs, two shadow paths, two resolves, antialiasing and culling.
    // Also two camera depth variants, a depth reduction, assignment and equal-depth color.
    const auto base = app.stats().indexed_textures ? 31u : app.stats().gpu_geometry ? 23u : 21u;
    if (app.stats().pipelines_created != base) return false;
    Draw cube{app.load_mesh(ASSET_DIR "block.gltf"),
              {app.load_texture(ASSET_DIR "tile.png")},
              {0, 0, -3}};
    const std::span draws{&cube, 1u};
    Lighting frame;
    frame.effect             = swap;
    frame.parameters[7]      = {0, 1, 0, 0};
    cube.material.effect     = flat;
    cube.material.parameters = {1, 0, 0};
    // A red surface must turn blue. The fullscreen shader paints the sky green.
    if (!app.render({}, draws, {}, frame, capture) || !checkColors(2, 1)) return false;
    cube.material.parameters = {0, 1, 0};
    frame.parameters[7]      = {1, 0, 0, 0};
    if (!app.render({}, draws, {}, frame, capture) || !checkColors(1, 0)) return false;

    // The resolve-only slot inherits the new default surface. A failed
    // replacement must keep that pipeline and all existing draw handles.
    cube.material.effect.reset();
    cube.material.parameters = {1, 0, 0};
    if (!app.reload_surface(EFFECT_DIR "flat.frag.spv") ||
        app.stats().pipelines_created != base + 2 || !app.render({}, draws, {}, frame, capture) ||
        !checkColors(2, 0))
        return false;
    if (app.reload_surface(EFFECT_DIR "missing.spv") || app.stats().pipelines_created != base + 2 ||
        !app.render({}, draws, {}, frame, capture) || !checkColors(2, 0))
        return false;
    if (!app.reload_surface({}) || app.stats().pipelines_created != base + 4 ||
        !app.render({}, draws, {}, frame, capture) || checkColors(2, 0))
        return false;
    cube.material.effect = flat;
    if (!app.render({}, draws, {}, frame, capture) || !checkColors(2, 0)) return false;

    // Invalid choices fail before submission, leaving the next frame usable.
    const auto submitted = app.stats().submitted;
    cube.material.effect = EffectId{3};
    if (app.render({}, draws)) return false;
    cube.material.effect.reset();
    frame.effect = EffectId{3};
    if (app.render({}, draws, {}, frame) || app.stats().submitted != submitted) return false;
    frame.effect = flat;
    if (!app.render({}, draws, {}, frame)) return false;
    if (!app.release_assets()) return false;
    frame.effect = swap;
    return app.render({}, {}, {}, frame, capture) && checkColors(0, 0);
}
}  // namespace

int main() {
    @autoreleasepool {
        if (!checkEffects()) {
            std::cerr << "Application shader check failed\n";
            return 1;
        }
    }
}
