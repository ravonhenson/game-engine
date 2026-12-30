#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

#include "engine/engine.h"

#define CHECK(...)                                                                               \
    do {                                                                                         \
        if (!(__VA_ARGS__)) {                                                                    \
            std::cerr << "Geometry check failed at " << __LINE__ << " " << #__VA_ARGS__ << "\n"; \
            return 1;                                                                            \
        }                                                                                        \
    } while (false)

namespace {
using namespace engine;
constexpr uint32_t indices[]   = {0, 1, 2, 0, 2, 3};
constexpr SurfaceVertex quad[] = {{{-.5f, -.5f, 0}, {0, 0, 1}},
                                  {{.5f, -.5f, 0}, {0, 0, 1}},
                                  {{.5f, .5f, 0}, {0, 0, 1}},
                                  {{-.5f, .5f, 0}, {0, 0, 1}}};
const Camera camera{{0, 0, 4}, 0, 0, .05f, 100, 2};

struct Fixture {
    Engine app;
    Texture white;
    Mesh square, triangle;
    graph::Inspection graph;
    profile::GeometryStats stats;
    Input input;
    HdrImage image;
    Lighting sun() const {
        Lighting light;
        light.geometry         = GeometryMode::gpu;
        light.sun_direction    = {0, 0, 1};
        light.shadow_extent    = 20;
        light.shadow_center    = {};
        light.cascaded_shadows = true;
        light.light_mode       = LightMode::all;
        return light;
    }
    Draw item(Vec3 at, Vec3 tint = {1, 0, 0}) const {
        Draw d{square, {white, tint}, at};
        d.material.unlit = true;
        return d;
    }
    bool render(std::span<const Draw> draws, Lighting light, const InstanceScene& scene = {}) {
        if (!app.poll(input) || !app.render(camera, draws, {}, light, nullptr, scene, &image))
            return false;
        graph = app.inspect_graph();
        std::vector<profile::Frame> frames;
        if (!app.drain_profiles(frames) || frames.size() != 1 || !frames[0].previous_geometry ||
            frames[0].completed_submission != graph.submission)
            return false;
        stats = *frames[0].previous_geometry;
        return !image.rgba.empty() &&
               std::ranges::all_of(image.rgba, [](float v) { return std::isfinite(v); });
    }
    bool has(const char* name) const {
        return std::ranges::any_of(graph.plan.steps, [&](const auto& s) { return s.name == name; });
    }
    float center(unsigned c) const {
        return image.rgba.at(4 * (image.width * (image.height / 2) + image.width / 2) + c);
    }
};

int ordinary(Fixture& f) {
    // 256 ordinary draws, two full ballot groups. One quarter is visible.
    // Another quarter lies BEHIND the camera but projects onto the receiver.
    std::array<Vec3, 4> positions{{{0, 0, 0}, {0, 0, 6}, {7, 0, 0}, {100, 0, 0}}};
    std::vector<Draw> draws;
    for (uint32_t i = 0; i < 256; ++i) {
        auto d      = f.item(positions[i % 4], (i / 4) % 2 ? Vec3{0, 1, 0} : Vec3{1, 0, 0});
        d.object_id = {i + 1};
        d.material.material_id = {5};  // Equal IDs do not imply equal data.
        draws.push_back(d);
    }
    auto light     = f.sun();
    light.geometry = GeometryMode::reference;
    CHECK(f.render(draws, light));
    const auto expected = f.image.rgba;
    CHECK(f.stats.camera.objects == 256 && f.stats.shadows[0].draws == 256);
    light.geometry = GeometryMode::gpu;
    CHECK(f.render(draws, light) && f.image.rgba == expected);
    CHECK(f.has("Geometry visibility") && f.has("Build indirect draws"));
    CHECK(!f.has("Geometry occlusion") && f.has("Geometry stats"));
    CHECK(f.stats.ordinary == 256 && f.stats.meshes == 1 && f.stats.materials == 2 &&
          f.stats.pages == 1);
    CHECK(f.stats.camera.calls == 2 && f.stats.camera.draws == 64 &&
          f.stats.camera.triangles == 128);
    CHECK(f.stats.prepass.draws == 64 && f.stats.shadows[0].draws == 128);
    CHECK(f.stats.shadows[1].draws == 192 && f.stats.shadows[2].triangles == 384);
    light.cull_shadow_casters = false;
    CHECK(f.render(draws, light) && f.image.rgba == expected);
    for (const auto& s : f.stats.shadows)
        CHECK(s.calls == 2 && s.draws == 256);
    // With actual direct lighting, dropping this offscreen caster changes pixels.
    auto receiver           = f.item({}, {1, 1, 1});
    receiver.material.unlit = false;
    receiver.cast_shadows   = false;
    std::array pair{receiver, f.item({0, 0, 6})};
    light.cull_shadow_casters = true;
    light.environment         = 0;
    CHECK(f.render(pair, light) && f.stats.camera.objects == 1 && f.stats.shadows[0].objects == 1);
    const auto shadowed = f.image.rgba;
    const auto dark     = f.center(0);
    light.geometry      = GeometryMode::reference;
    CHECK(f.render(pair, light) && f.image.rgba == shadowed);
    pair[1].cast_shadows = false;
    CHECK(f.render(pair, light) && f.center(0) > dark + .1f);
    return 0;
}

int instances(Fixture& f) {
    // Interleaved models cross several 128-lane blocks per LOD.
    std::array<InstanceModel, 2> models;
    for (uint32_t i = 0; i < 2; ++i) {
        auto d                  = f.item({}, i ? Vec3{0, 1, 0} : Vec3{1, 0, 0});
        models[i]               = {d, d, 0, 1, 8};
        models[i].far_mesh.mesh = f.triangle;
    }
    std::array<Vec3, 5> at{{{0, 0, 0}, {7, 0, 0}, {0, 0, 6}, {0, 0, -10}, {100, 0, 0}}};
    std::vector<Instance> units;
    for (uint32_t i = 0; i < 640; ++i)
        units.push_back({at[i % 5], 0, i % 2, i % 2, 1, {1000 + i}});
    std::array poses{model_matrix({}, {1, 1, 1}, 0), model_matrix({.2f, 0, 0}, {1, 1, 1}, 0)};
    InstanceScene scene{models, units, poses, 1, Submission::GpuCull};
    auto light     = f.sun();
    light.geometry = GeometryMode::reference;
    CHECK(f.render({}, light, scene));
    auto expected  = f.image.rgba;
    light.geometry = GeometryMode::gpu;
    CHECK(f.render({}, light, scene) && f.image.rgba == expected);
    CHECK(f.stats.camera.objects == 256 && f.stats.camera.detailed == 128 &&
          f.stats.camera.draws == 4);
    CHECK(f.stats.camera.triangles == 384 && f.stats.shadows[0].objects == 384);
    CHECK(f.stats.shadows[1].triangles == 512 && f.stats.shadows[2].objects == 512);
    light.geometry = GeometryMode::legacy;
    CHECK(f.render({}, light, scene) && f.stats.camera.objects == 256 &&
          f.stats.camera.triangles == 384 && f.stats.prepass.objects == 256);
    light.geometry                  = GeometryMode::gpu;
    models[0].far_mesh.cast_shadows = false;
    std::ranges::reverse(units);
    CHECK(f.render({}, light, scene) && f.stats.shadows[2].objects == 256);
    expected       = f.image.rgba;
    light.geometry = GeometryMode::reference;
    CHECK(f.render({}, light, scene) && f.image.rgba == expected);
    return 0;
}

int occlusion(Fixture& f) {
    auto wall    = f.item({0, 0, 1});
    wall.scale   = {8, 8, 1};
    auto target  = f.item({}, {0, 1, 0});
    target.scale = {.3f, .3f, 1};
    std::array draws{target, wall};
    auto light       = f.sun();
    light.shadows    = false;
    light.light_mode = LightMode::automatic;
    light.geometry   = GeometryMode::hiz;
    CHECK(f.render(draws, light) && f.center(0) > .9f);
    CHECK(f.stats.prepass.draws == 2 && f.stats.camera.draws == 1);
    CHECK(f.has("Depth pyramid") && f.has("Geometry occlusion") && !f.has("Light assignment"));
    light.geometry = GeometryMode::predict;
    CHECK(f.render(draws, light) && f.stats.prepass.draws == 2 && !f.graph.previous_depth);
    const auto first = f.graph.submission;
    CHECK(f.render(draws, light) && f.graph.previous_depth == first);
    CHECK(f.stats.prepass.draws == 1 && f.stats.camera.draws == 1 &&
          f.stats.previous_depth == first);
    // The wall moves entirely out of view. The old pyramid would reject the
    // green object. A clear current pyramid must recover it on this very frame.
    draws[1].position.x = 20;
    CHECK(f.render(draws, light) && f.graph.previous_depth == first + 1);
    CHECK(!f.stats.prepass.draws && f.stats.camera.draws == 1 && f.center(1) > .9f);
    auto exposed = f.image.rgba;
    f.app.reset_history();
    CHECK(f.render(draws, light) && !f.graph.previous_depth && f.image.rgba == exposed);
    light.render_scale = .615f;
    CHECK(f.render(draws, light) && !f.graph.previous_depth && f.center(1) > .9f);
    CHECK(f.render(draws, light) && f.graph.previous_depth + 1 == f.graph.submission);
    light.render_scale = 1;
    light.geometry     = GeometryMode::reference;
    CHECK(f.render(draws, light) && f.image.rgba == exposed);
    // A hole in an alpha mask and a blended layer must not occlude the target.
    draws[1]                = wall;
    light.geometry          = GeometryMode::hiz;
    draws[1].material.alpha = {AlphaMode::mask, 0, .5f};
    CHECK(f.render(draws, light) && f.stats.camera.draws == 2 && f.center(1) > .9f);
    draws[1].material.alpha = {AlphaMode::blend, .5f};
    CHECK(f.render(draws, light) && f.stats.camera.draws == 2 && f.stats.prepass.draws == 1);
    auto blended   = f.image.rgba;
    light.geometry = GeometryMode::reference;
    CHECK(f.render(draws, light) && f.image.rgba == blended);
    return 0;
}

int transitions(Fixture& f) {
    auto light     = f.sun();
    auto d         = f.item({});
    auto transform = d.matrix();
    transform[0]   = -1.5f;
    transform[4]   = .35f;
    transform[5]   = .7f;
    d.world_matrix = transform;
    const std::span draws(&d, 1);
    d.lod = DrawLod{f.triangle, -1};
    CHECK(!f.app.render(camera, draws, {}, light));
    d.lod = DrawLod{f.triangle, std::numeric_limits<float>::infinity()};
    CHECK(!f.app.render(camera, draws, {}, light));
    d.lod = DrawLod{f.triangle, 4};
    for (float distance : {4.f, 4.5f, 3.f}) {
        d.lod->distance = distance;
        light.geometry  = GeometryMode::reference;
        CHECK(f.render(draws, light));
        const auto expected = f.image.rgba;
        light.geometry      = GeometryMode::gpu;
        CHECK(f.render(draws, light) && f.image.rgba == expected);
        CHECK(f.stats.camera.draws == 1 && f.stats.camera.triangles == (distance > 4 ? 2 : 1));
        CHECK(f.stats.shadows[2].triangles == f.stats.camera.triangles);
    }
    // The motion history must reject a transition even though the draw ID
    // and primary handle are both unchanged.
    d.object_id = {1};
    d.world_matrix.reset();
    d.lod             = DrawLod{f.square, 5};
    light.temporal_aa = true;
    light.shadows     = false;
    TemporalImage temporal;
    auto weight = [&] {
        const auto& im = temporal.result;
        return im.rgba[4 * ((im.height / 2) * im.width + im.width / 2) + 3];
    };
    auto frame = [&] {
        return f.app.render(camera, draws, {}, light, nullptr, {}, nullptr, &temporal);
    };
    CHECK(frame() && frame() && weight() > 0);
    d.lod->distance = 2;
    CHECK(frame() && weight() < 0);
    CHECK(frame() && weight() > 0);
    auto stale = f.triangle;
    CHECK(f.app.release_mesh(f.triangle));
    CHECK(f.app.set_mesh(f.triangle, quad, std::span(indices).first<3>()));
    CHECK(f.triangle.geometry_id != stale.geometry_id && f.app.stats().meshes.pages == 1);
    d.lod->mesh = stale;
    CHECK(!frame());
    d.lod->mesh = f.triangle;
    CHECK(frame());
    std::vector<profile::Frame> completed;
    CHECK(f.app.drain_profiles(completed));
    return 0;
}
}  // namespace

int main(int argc, char**) {
    Fixture f;
    CHECK(f.app.open(320, 201, "GPU draw lists", {}, {}, {}, {.indexed_textures = argc == 1}));
    if (!f.app.stats().gpu_geometry) return 77;
    CHECK(f.app.enable_profiling(engine::profile::Detail::graph));
    f.white = f.app.white_texture();
    CHECK(f.app.set_mesh(f.square, quad, indices));
    CHECK(f.app.set_mesh(f.triangle, quad, std::span(indices).first<3>()));
    CHECK(f.app.stats().meshes.live == 2 && f.app.stats().meshes.pages == 1);
    if (ordinary(f) || instances(f) || occlusion(f) || transitions(f)) return 1;
    // Reuse fixed bindings while transforms change, then invalidate them in place.
    auto d     = f.item({});
    auto light = f.sun();
    const std::span draws(&d, 1);
    CHECK(f.render(draws, light) && f.render(draws, light));
    d.position.x = 100;
    CHECK(f.render(draws, light) && f.stats.reused_groups && !f.stats.camera.draws);
    d.position.x    = 0;
    d.material.tint = {0, 1, 0};
    CHECK(f.render(draws, light) && !f.stats.reused_groups && f.center(1) > .9f);
    CHECK(f.app.set_mesh(f.square, quad, std::span(indices).first<3>()));
    CHECK(f.render(draws, light) && !f.stats.reused_groups && f.stats.camera.triangles == 1);
    CHECK(f.app.render(camera, draws, {}, light));
    CHECK(f.app.release_assets() && f.app.stats().meshes.live == 0);
    std::vector<profile::Frame> pending;
    CHECK(f.app.drain_profiles(pending) && pending.size() == 1 && pending[0].previous_geometry &&
          pending[0].previous_geometry->camera.triangles == 1);
    return 0;
}
