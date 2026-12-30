// Verify captured pixels, including what a cutout casts onto a separate mesh.
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>

#include "engine/engine.h"
#include "platform/platform.h"

#define CHECK(...)                                                                               \
    do {                                                                                         \
        if (!(__VA_ARGS__)) {                                                                    \
            std::cerr << "material pixel check at " << __LINE__ << ": " << #__VA_ARGS__ << "\n"; \
            return 1;                                                                            \
        }                                                                                        \
    } while (false)

int main() {
    using namespace engine;
    Engine app;
    // This test changes the caster set on every draw and reads it back on the next draw.
    CHECK(app.open(480, 320, "Material pixels", {}, nullptr, nullptr, {.frames_in_flight = 1}));
    CHECK(app.enable_profiling(profile::Detail::shadows));
    Input input;
    CHECK(app.poll(input));
    const SurfaceVertex quad[] = {{{-1, -1, 0}, {0, 0, 1}, 0, 1},
                                  {{1, -1, 0}, {0, 0, 1}, 1, 1},
                                  {{1, 1, 0}, {0, 0, 1}, 1, 0},
                                  {{-1, 1, 0}, {0, 0, 1}, 0, 0}};
    const uint32_t indices[]   = {0, 1, 2, 0, 2, 3};
    Mesh mesh;
    CHECK(app.set_mesh(mesh, quad, indices));
    const auto white = app.white_texture();
    const auto path  = (std::filesystem::path(FIXTURE_DIR) / "material.png").string();
    std::filesystem::create_directories(FIXTURE_DIR);
    Lighting lighting{
        .sun_radiance = {}, .environment = 0, .shadows = false, .antialiasing = false};
    auto capture = [&](std::span<const Draw> draws, platform::Pixels& image) {
        return app.render({}, draws, {}, lighting, path.c_str()) &&
               platform::load_image(path.c_str(), image);
    };
    auto channel = [](const platform::Pixels& image, unsigned c) {
        return int(image.rgba[((image.height / 2) * image.width + image.width / 2) * 4 + c]);
    };

    // Two layers in front of an opaque object and one layer behind it.
    Draw nearLayer{mesh, {white, {1, 0, 0}}, {0, 0, -2}};
    nearLayer.material.unlit = true;
    nearLayer.material.alpha = {AlphaMode::blend, .5f};
    auto farLayer            = nearLayer;
    farLayer.position.z      = -3;
    farLayer.material.tint   = {0, 0, 1};
    auto base                = nearLayer;
    base.position.z          = -4;
    base.material.tint       = {0, 0, 0};
    base.material.alpha      = {AlphaMode::opaque, 0};  // opaque ignores alpha
    auto behind              = nearLayer;
    behind.position.z        = -5;
    behind.material.tint     = {0, 1, 0};
    std::array layers{nearLayer, base, farLayer, behind};
    platform::Pixels a, b;
    CHECK(capture(layers, a));
    std::reverse(layers.begin(), layers.end());
    CHECK(capture(layers, b) && a.rgba == b.rgba);
    CHECK(channel(a, 0) > channel(a, 2) + 15 && channel(a, 2) > 80 && channel(a, 1) < 4);

    auto cutout           = nearLayer;
    cutout.material.alpha = {AlphaMode::mask, .49f, .5f};
    CHECK(capture({&cutout, 1}, a) && channel(a, 0) < 4);
    cutout.material.alpha.factor = .5f;
    CHECK(capture({&cutout, 1}, b) && channel(b, 0) > 180);
    cutout.material.alpha.cutoff = 2.f;
    CHECK(capture({&cutout, 1}, a) && channel(a, 0) < 4);
    cutout.material.alpha.factor = -1.f;
    CHECK(!app.render({}, {&cutout, 1}));

    // A light at +X,+Z projects the small offset blocker onto the image center.
    lighting.shadows       = true;
    lighting.sun_direction = {1, 0, 1};
    lighting.sun_radiance  = {4, 4, 4};
    Draw receiver{mesh, {white}, {0, 0, -5}, {3, 3, 1}};
    cutout.position       = {2, 0, -3};
    cutout.scale          = {.6f, .6f, 1};
    cutout.material.alpha = {AlphaMode::mask, 1, .5f};
    std::array casters{receiver, cutout};
    CHECK(capture(casters, a));
    const auto noShadows = app.stats().frame.previous_shadows;
    CHECK(noShadows && !noShadows->count && !noShadows->gpu_ms);
    casters[1].material.alpha.factor = 0;
    CHECK(capture(casters, b));
    CHECK(channel(a, 0) < 8 && channel(b, 0) > 120);
    const auto single = app.stats().frame.previous_shadows;
    CHECK(single && single->count == 1 && single->cascades[0].draws == 2);
    CHECK(single->cascades[0].masked_triangles == 2 && single->cascades[0].triangles == 4);
    CHECK(!app.stats().timestamp_bits ||
          (single->gpu_ms && single->gpu_ms == single->cascades[0].gpu_ms));

    // At a small translated map, a fixed world-space origin would lose this shadow.
    lighting.shadow_center           = {0, 0, -5};
    lighting.shadow_extent           = .9f;
    casters[1].position              = {.75f, 0, -4.25f};
    casters[1].scale                 = {.2f, .2f, 1};
    casters[1].material.alpha.factor = 1;
    CHECK(capture(casters, a));
    CHECK(channel(a, 0) < 8);
    lighting.cull_shadow_casters = false;
    CHECK(capture(casters, b) && a.rgba == b.rgba);

    // This blocker is behind the viewer but directly between the sun and the
    // visible receiver. It must be retained in a camera-relative cascade.
    lighting.shadow_extent    = 40;
    lighting.cascaded_shadows = true;
    casters[1].position       = {6, 0, 1};
    casters[1].scale          = {.6f, .6f, 1};
    CHECK(capture(casters, a) && channel(a, 0) < 8);
    lighting.cull_shadow_casters = true;
    CHECK(capture(casters, b) && a.rgba == b.rgba);

    // Half-widths 2, 5, 10. The fourth quad misses all tiles. The last
    // draw's reflected, sheared bounds overlap the first tile at its edge.
    lighting.shadow_extent = 10;
    lighting.sun_direction = {0, 0, 1};
    std::array<Draw, 6> tiles;
    for (auto& draw : tiles)
        draw = {mesh, {white}, {0, 0, -4}};
    tiles[1].position.x     = 3.5f;
    tiles[1].material.alpha = {AlphaMode::mask, 1, .5f};
    tiles[2].position.x     = 7.5f;
    tiles[3].position.x     = 14;
    tiles[4].cast_shadows   = false;
    auto shear              = model_matrix({5.5f, 0, -4}, {-2, 1, 1}, 0);
    shear[4]                = 2;
    tiles[5].world_matrix   = shear;
    CHECK(capture(tiles, a));
    lighting.cull_shadow_casters = false;
    CHECK(capture(tiles, b) && a.rgba == b.rgba);
    const auto stats  = app.stats();
    const auto& split = stats.frame.previous_shadows;
    CHECK(split && split->count == 3);
    double sum = 0;
    for (unsigned i = 0; i < split->count; ++i) {
        const auto& tile = split->cascades[i];
        CHECK(tile.draws == 2 + i && tile.triangles == 2 * tile.draws);
        CHECK(tile.masked_draws == (i == 0 ? 0 : 1));
        CHECK(tile.masked_triangles == 2 * tile.masked_draws);
        CHECK(bool(tile.gpu_ms) == bool(stats.timestamp_bits));
        sum += tile.gpu_ms.value_or(0);
    }
    if (stats.timestamp_bits) {
        CHECK(split->gpu_ms && std::abs(sum - *split->gpu_ms) < 1e-6);
        CHECK(stats.frame.previous_gpu_ms && *stats.frame.previous_gpu_ms >= *split->gpu_ms);
    }
    lighting.shadow_center.x = std::numeric_limits<float>::infinity();
    CHECK(!app.render({}, tiles, {}, lighting));
    lighting.shadow_center       = {};
    lighting.cull_shadow_casters = true;

    lighting.shadows      = false;
    lighting.sun_radiance = {};
    PointLight lamp{{0, 0, -3}, {12, 0, 0}, 6};
    lighting.points = {&lamp, 1};
    CHECK(capture({&receiver, 1}, a));
    const auto reference = app.stats().frame.previous_shadows;
    CHECK(reference && reference->count == 3);
    for (const auto& tile : reference->cascades)
        CHECK(tile.draws == 5 && tile.triangles == 10);
    lamp.range = 1;
    CHECK(capture({&receiver, 1}, b));
    CHECK(channel(a, 0) > 100 && channel(a, 1) < 4 && channel(b, 0) < 4);
    std::array<PointLight, 65> many{};
    many.back()     = {{0, 0, -3}, {12, 0, 0}, 6};
    lighting.points = many;
    CHECK(capture({&receiver, 1}, b));
    CHECK(channel(b, 0) == channel(a, 0));
    many.back().range = -1;
    CHECK(!app.render({}, {&receiver, 1}, {}, lighting));
    return 0;
}
