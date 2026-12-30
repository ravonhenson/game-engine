#include <algorithm>
#include <array>
#include <iostream>
#include <type_traits>

#include "engine/engine.h"
#include "platform/platform.h"

#define CHECK(...)                                                                               \
    do {                                                                                         \
        if (!(__VA_ARGS__)) {                                                                    \
            std::cerr << "Scene ID check failed at " << __LINE__ << " " << #__VA_ARGS__ << "\n"; \
            return 1;                                                                            \
        }                                                                                        \
    } while (false)

int main() {
    using namespace engine;
    static_assert(!std::is_convertible_v<ObjectId, GeometryId>);
    static_assert(sizeof(Instance) == 32 && offsetof(Instance, object_id) == 28);
    CHECK(!ObjectId{} && ObjectId::create().value >= 0x80000000u);
    Engine app;
    const EffectProgram ids{.surface = IDENTITY_SHADER};
    CHECK(app.open(400, 240, "Visible identity", {&ids, 1}));
    const SurfaceVertex triangle[] = {
        {{-.4f, -.7f, 0}, {0, 0, 1}}, {{.4f, -.7f, 0}, {0, 0, 1}}, {{0, .7f, 0}, {0, 0, 1}}};
    constexpr uint32_t indices[] = {0, 1, 2};
    Mesh a, b;
    CHECK(app.set_mesh(a, triangle, indices));
    const auto stale = a;
    CHECK(app.set_mesh(a, triangle, indices) && a == stale && a.geometry_id);
    CHECK(app.release_mesh(a) && app.set_mesh(a, triangle, indices));
    CHECK(a.id == stale.id && a.geometry_id != stale.geometry_id);
    auto invalid = stale;
    CHECK(!app.set_mesh(invalid, triangle, indices) && !app.release_mesh(invalid));
    const Material material{app.white_texture()};
    const Draw dead{stale, material, {}};
    CHECK(!app.render({}, {&dead, 1}) && !app.stats().submitted);
    CHECK(app.set_mesh(b, triangle, indices) && a.geometry_id != b.geometry_id);

    auto draw = [&](Mesh mesh, float x, uint32_t object, uint32_t surface) {
        Draw item{mesh, material, {x, 0, 0}};
        item.object_id            = {object};
        item.material.material_id = {surface};
        return item;
    };
    std::array objects{draw(a, -2.f, 1, 11), draw(b, 2.f, 2, 12)};
    auto first = draw(a, 0, 0, 13), second = draw(b, 0, 0, 14);
    std::array models{InstanceModel{first, second, 0, 1, 20},
                      InstanceModel{first, second, 0, 1, 0}};
    std::array<Instance, 4> units{};
    units[0].position.x = -1;
    units[1].model      = 1;
    units[2].position.x = 1;
    units[3].position.x = 100;  // Clipped, still part of the input permutation.
    for (uint32_t i = 0; i < units.size(); ++i)
        units[i].object_id = {3 + i};
    std::array<PointLight, 6> lights{};
    for (uint32_t i = 0; i < lights.size(); ++i)
        lights[i] = {{i == 5 ? 1.f : -1.f, 2, 2}, {1, 1, 1}, 0, {i + 1}};
    PointLight primary{{}, {}, 0, {9}};
    Lighting lighting;
    lighting.shadows = lighting.antialiasing = false;
    lighting.effect                          = {1};
    lighting.points                          = lights;
    lighting.sun_id                          = {10};
    InstanceScene population{models, units, {}, 0, Submission::GpuCull};
    const Camera eye{{0, 0, 4}};
    platform::Pixels pixels;
    auto capture = [&] {
        Input input;
        constexpr auto path = "graph-identities.png";
        return app.poll(input) && app.render(eye, objects, primary, lighting, path, population) &&
               platform::load_image(path, pixels);
    };
    CHECK(capture());
    const auto reference = pixels.rgba;
    std::ranges::reverse(objects);
    std::ranges::reverse(lights);
    std::ranges::reverse(units);
    std::ranges::reverse(models);
    for (auto& unit : units)
        unit.model ^= 1;
    for (const auto submission : {Submission::GpuCull, Submission::Individual, Submission::Indirect,
                                  Submission::GpuOcclusion, Submission::Instanced}) {
        population.submission = submission;
        CHECK(capture() && pixels.rgba == reference);
    }
    if (app.stats().gpu_geometry) {
        for (auto mode : {GeometryMode::gpu, GeometryMode::hiz, GeometryMode::predict}) {
            lighting.geometry = mode;
            CHECK(capture() && pixels.rgba == reference);
        }
    }
    // Prove the shader reads each identity rather than accepting a constant image.
    population.submission = Submission::GpuCull;
    auto changes          = [&](auto& id) {
        ++id.value;
        const bool changed = capture() && pixels.rgba != reference;
        --id.value;
        return changed;
    };
    CHECK(changes(objects[0].object_id) && changes(objects[1].material.material_id));
    CHECK(changes(units[1].object_id) && changes(models[0].far_mesh.material.material_id));
    CHECK(changes(lights[0].light_id) && changes(primary.light_id) && changes(lighting.sun_id));
    objects[1].mesh = b;
    CHECK(capture() && pixels.rgba != reference);
    objects[1].mesh         = a;
    models[0].far_mesh.mesh = a;
    CHECK(capture() && pixels.rgba != reference);
    models[0].far_mesh.mesh = b;
    CHECK(capture() && pixels.rgba == reference);
    return 0;
}
