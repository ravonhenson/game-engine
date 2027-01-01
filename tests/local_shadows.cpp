#include <algorithm>
#include <array>
#include <fstream>
#include <vector>

#include "engine/engine.h"
#include "path_test.h"
#include "styles.h"

namespace {
using namespace test;
constexpr Camera eye{{}, 0, 0, .05f, 64, 1.5f};
constexpr PointLight lamp{{2, 0, -.5f}, {18, 18, 18}, 9, {1}};
constexpr SpotLight cone{lamp.position, lamp.intensity, 9, {-2, 0, -3.5f}, .35f, .65f, {2}};
Lighting setup() {
    auto light    = dark();
    light.shadows = light.antialiasing = false;
    light.light_mode                   = LightMode::clustered;
    light.local_shadows.filter         = LocalShadowFilter::hard;
    return light;
}
Scene panels(float t = .5f) {
    Scene scene;
    add(scene, -4, 6);
    auto& blocker      = add(scene, -4 + 3.5f * t);
    blocker.position.x = 2 * t;
    // Hold the projected edge on the receiver fixed as the blocker moves.
    blocker.scale = {.62f * (1 - t), .75f, 1};
    return scene;
}
struct Fixture {
    Engine app;
    Input input;
    HdrImage image;
    profile::LocalShadowStats atlas;
    profile::GeometryStats geometry;
    bool render(std::span<const Draw> draws, Lighting light, PointLight primary = {},
                const InstanceScene& scene = {}) {
        if (!app.poll(input) || !app.render(eye, draws, primary, light, nullptr, scene, &image))
            return false;
        atlas     = app.stats().local_shadows;
        auto plan = app.inspect_graph().plan;
        auto pass = std::ranges::any_of(plan.steps,
                                        [](const auto& s) { return s.name == "Local shadows"; });
        std::vector<profile::Frame> frames;
        if (pass != (atlas.faces != 0) || !app.drain_profiles(frames) || frames.size() != 1)
            return false;
        geometry = frames[0].previous_geometry.value_or(profile::GeometryStats{});
        return !image.rgba.empty() &&
               std::ranges::all_of(image.rgba, [](float x) { return std::isfinite(x); });
    }
    float value(int offset = 0) const {
        return image.rgba.at(4 * ((image.height / 2) * image.width + image.width / 2 + offset));
    }
};

int maps(Fixture& f) {
    auto draws = f.app.upload_scene(panels());
    CHECK(draws.size() == 2);
    auto light   = setup();
    auto point   = lamp;
    light.points = {&point, 1};
    CHECK(f.render(draws, light) && f.value() == 0);
    CHECK(f.atlas.updated == 1 && f.atlas.faces == 6 && f.atlas.atlas_bytes >= 4096u * 4096 * 4);
    const auto hard = f.image.rgba;
    CHECK(f.render(draws, light) && f.image.rgba == hard && f.atlas.reused == 1 && !f.atlas.faces);
    light.local_shadows.filter = LocalShadowFilter::soft;
    CHECK(f.render(draws, light) && f.image.rgba == hard && f.atlas.reused == 1);
    light.local_shadows.filter = LocalShadowFilter::pcf;
    CHECK(f.render(draws, light) && f.value() == 0 && f.image.rgba != hard && f.atlas.reused == 1);
    light.local_shadows.filter = LocalShadowFilter::hard;
    point.radius               = 4;
    CHECK(f.render(draws, light) && f.value() == 0 && f.atlas.reused == 1);
    point.source_radius = .16f;
    CHECK(f.render(draws, light) && f.atlas.reused == 1);
    point.cast_shadows = false;
    CHECK(f.render(draws, light) && f.value() > .1f && !f.atlas.requested && !f.atlas.atlas_bytes);
    point        = lamp;
    light.points = {};
    CHECK(f.render(draws, light, point) && f.value() == 0 && f.atlas.faces == 6);
    draws[1].position.y = 2;
    CHECK(f.render(draws, light, point) && f.value() > .2f && f.atlas.updated == 1);
    draws[1].position.y = 0;
    auto spot           = cone;
    light.spots         = {&spot, 1};
    CHECK(f.render(draws, light) && f.value() == 0 && f.atlas.faces == 1);
    spot.direction = {1, 0, -1};
    CHECK(f.render(draws, light) && f.atlas.faces == 1);
    draws[1].cast_shadows = false;
    CHECK(f.render(draws, light) && f.value() == 0);
    spot.direction = cone.direction;
    CHECK(f.render(draws, light) && f.value() > .2f && f.atlas.faces == 1);
    draws[1].cast_shadows = true;
    CHECK(f.render(draws, light) && f.value() == 0 && f.atlas.faces == 1);
    spot.outer_angle = 1.5f;
    CHECK(f.render(draws, light) && f.value() == 0 && f.atlas.faces == 6);
    light.spots  = {};
    light.points = {&point, 1};
    // The lamp and blocker are now behind the eye. A camera-visible list
    // cannot supply the casters. The far panel should be the only visible draw.
    point.position.z  = 2;
    point.range       = 12;
    point.intensity   = white * 64.f;
    draws[1].position = {1.5f, 0, .5f};
    light.geometry    = GeometryMode::legacy;
    CHECK(f.render(draws, light) && f.value() == 0);
    const auto offscreen = f.image.rgba;
    if (f.app.stats().gpu_geometry) {
        light.geometry = GeometryMode::reference;
        CHECK(f.render(draws, light) && f.image.rgba == offscreen);
        const auto all = f.geometry.local_shadows.objects;
        CHECK(all == 12);
        light.geometry = GeometryMode::gpu;
        CHECK(f.render(draws, light) && f.image.rgba == offscreen);
        CHECK(f.geometry.camera.objects == 1 && f.geometry.local_shadows.objects > 0 &&
              f.geometry.local_shadows.objects < all);
        light.cull_shadow_casters = false;
        CHECK(f.render(draws, light) && f.image.rgba == offscreen &&
              f.geometry.local_shadows.objects == all);
        light.cull_shadow_casters = true;
    }
    // Each built-in look must read the same visibility, including the all-light reference.
    for (auto effect : {sandbox::pbr, sandbox::toon, sandbox::zine}) {
        sandbox::Style style;
        style.effect = effect;
        auto view    = style.apply(light);
        CHECK(f.render(draws, view));
        auto shadowed   = f.image.rgba;
        view.light_mode = LightMode::all;
        CHECK(f.render(draws, view) && f.image.rgba == shadowed);
        point.cast_shadows = false;
        CHECK(f.render(draws, view) && f.image.rgba != shadowed);
        point.cast_shadows = true;
    }
    draws[1].position.x = 32;
    CHECK(f.render(draws, light) && f.value() > .2f && f.atlas.updated == 1);
    draws[1].position.x = 33;
    CHECK(f.render(draws, light) && f.atlas.reused == 1);
    draws[1].position.x = 1.5f;
    CHECK(f.render(draws, light) && f.value() == 0 && f.atlas.updated == 1);
    return 0;
}

int insideSource(Fixture& f) {
    auto scene   = panels();
    auto& d      = scene.draws[1];
    d.position   = {1.9f, 0, -.675f};
    d.scale      = {.03f, .03f, 1};
    auto light   = setup();
    auto point   = lamp;
    light.points = {&point, 1};
    auto draws   = f.app.upload_scene(scene);
    CHECK(draws.size() == 2);
    CHECK(f.render(draws, light) && f.value() == 0);
    // The panel is wholly inside the emitting sphere. The first visible
    // point on the light lies closer than every point of the panel.
    point.source_radius = .3f;
    CHECK(f.render(draws, light) && f.atlas.reused == 1 && f.value() > .2f);
    auto clear                 = f.value();
    light.local_shadows.filter = LocalShadowFilter::soft;
    CHECK(f.render(draws, light) && f.atlas.reused == 1 && close(f.value(), clear));
    return 0;
}
int motion(Fixture& f) {
    auto draws = f.app.upload_scene(panels());
    CHECK(draws.size() == 2);
    auto light  = setup();
    auto spot   = cone;
    light.spots = {&spot, 1};
    // Keep the receiver at the center of the cone. First move just the
    // light, then freeze it and move just the obstructing panel.
    for (float x : {2.f, 2.4f, 2.8f, 3.2f, 3.6f}) {
        spot.position.x  = x;
        spot.direction.x = -x;
        CHECK(f.render(draws, light) && f.atlas.faces == 1);
        CHECK(x < 2.62f ? f.value() == 0 : f.value() > .07f);
    }
    for (float x : {1.2f, 1.4f, 1.6f, 1.8f}) {
        draws[1].position.x = x;
        CHECK(f.render(draws, light) && f.atlas.faces == 1);
        CHECK(x > 1.49f ? f.value() == 0 : f.value() > .07f);
    }

    // Cross the -X / -Z cube seam. A filtered sample can belong to
    // either face. All taps through the middle of the panel stay dark.
    auto point                 = lamp;
    point.source_radius        = .13f;
    light.spots                = {};
    light.points               = {&point, 1};
    light.local_shadows.filter = LocalShadowFilter::soft;
    for (float x : {3.46f, 3.5f, 3.54f}) {
        point.position.x = x;
        CHECK(f.render(draws, light) && f.atlas.faces == 6);
        for (int j = -2; j <= 2; ++j)
            CHECK(f.value(j) == 0);
    }
    // Replacing a mesh in place must invalidate the old silhouette.
    std::array<SurfaceVertex, 4> vertices{{{{-1, -1, 0}, {0, 0, 1}},
                                           {{1, -1, 0}, {0, 0, 1}},
                                           {{1, 1, 0}, {0, 0, 1}},
                                           {{-1, 1, 0}, {0, 0, 1}}}};
    constexpr uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    Mesh handle;
    CHECK(f.app.set_mesh(handle, vertices, indices));
    draws[1].mesh = handle;
    CHECK(f.render(draws, light) && f.value() == 0 && f.atlas.updated == 1);
    CHECK(f.render(draws, light) && f.atlas.reused == 1);
    for (auto& v : vertices)
        v.position.y += 3;
    CHECK(f.app.set_mesh(handle, vertices, indices));
    draws[1].mesh = handle;
    CHECK(f.render(draws, light) && f.value() > .07f && f.atlas.updated == 1);
    CHECK(f.app.release_mesh(handle));
    return 0;
}

int casters(Fixture& f) {
    auto scene                = panels();
    auto mask                 = panel();
    mask.vertices[0].color[3] = mask.vertices[3].color[3] = 0;
    auto& d                                               = scene.draws[1];
    d.mesh                                                = scene.add_mesh(mask);
    d.material.vertex_colors                              = true;
    d.material.alpha                                      = {AlphaMode::mask, 1, .5f};
    auto draws                                            = f.app.upload_scene(scene);
    CHECK(draws.size() == 2);
    auto light   = setup();
    light.points = {&lamp, 1};
    CHECK(f.render(draws, light));
    const auto offset = static_cast<int>(f.image.height * .05f);
    CHECK(f.value(-offset) > .2f && f.value(offset) == 0);
    draws[1].material.vertex_colors = false;
    CHECK(f.render(draws, light) && f.atlas.updated == 1 && f.value(-offset) == 0);
    draws[1].material.alpha = {AlphaMode::mask, 0, .5f};
    CHECK(f.render(draws, light) && f.atlas.updated == 1 && f.value(offset) > .2f);
    // Change only the joint palette, leaving both the actor and pose index fixed.
    Draw actor     = draws[0];
    actor.position = {};
    actor.scale    = {1, 1, 1};
    std::array models{InstanceModel{actor, actor, 0, 4, 10}};
    std::array actors{Instance{draws[1].position, 0, 0, 0, .35f, {9}}};
    std::array<Mat4, 1> poses{model_matrix({}, white, 0)};
    InstanceScene population{models, actors, poses, 1, Submission::GpuCull};
    draws.resize(1);
    CHECK(f.render(draws, light, {}, population) && f.value() == 0);
    CHECK(f.render(draws, light, {}, population) && f.atlas.reused == 1);
    poses[0] = model_matrix({0, 2, 0}, white, 0);
    CHECK(f.render(draws, light, {}, population) && f.value() > .2f && f.atlas.updated == 1);
    poses[0] = model_matrix({}, white, 0);
    CHECK(f.render(draws, light, {}, population) && f.value() == 0 && f.atlas.updated == 1);
    actors[0].position.y = 1;
    CHECK(f.render(draws, light, {}, population) && f.value() > .2f && f.atlas.updated == 1);
    actors[0].position.y = 0;
    CHECK(f.render(draws, light, {}, population) && f.value() == 0 && f.atlas.updated == 1);
    models[0].far_mesh.cast_shadows = false;
    CHECK(f.render(draws, light, {}, population) && f.value() > .2f && f.atlas.updated == 1);
    return 0;
}

int budget(Fixture& f) {
    auto draws = f.app.upload_scene(panels());
    CHECK(draws.size() == 2);
    auto light = setup();
    std::array points{lamp, lamp};
    points[0].intensity             = {36, 0, 0};
    points[1].light_id              = {2};
    points[1].intensity             = {0, 18, 0};
    light.points                    = points;
    light.local_shadows.max_updates = 1;
    CHECK(f.render(draws, light) && f.atlas.updated == 1 && f.atlas.deferred == 1);
    const auto mid = 4 * ((f.image.height / 2) * f.image.width + f.image.width / 2);
    CHECK(f.value() == 0 && f.image.rgba[mid + 1] > .2f);
    CHECK(f.render(draws, light) && f.atlas.reused == 1 && f.atlas.updated == 1 &&
          !f.atlas.deferred);
    CHECK(f.value() == 0 && f.image.rgba[mid + 1] == 0);
    std::ranges::reverse(points);
    CHECK(f.render(draws, light) && f.atlas.reused == 2 && f.image.rgba[mid + 1] == 0);
    // Both projections are dirty. The deferred green lamp must not sample its stale tile.
    points[0].position.y = points[1].position.y = .1f;
    CHECK(f.render(draws, light) && f.atlas.deferred == 1 && !f.atlas.reused && f.value() == 0 &&
          f.image.rgba[mid + 1] > .2f);
    CHECK(f.render(draws, light) && f.atlas.updated == 1 && f.atlas.reused == 1 &&
          f.image.rgba[mid + 1] == 0);
    points[0].position.x = -2;
    CHECK(f.render(draws, light) && f.atlas.updated == 1 && f.atlas.reused == 1 &&
          f.image.rgba[mid + 1] > .2f);
    // Distinct projections must follow the light ID through a reorder.
    // Reversing importance changes the logical addresses a second time.
    std::ranges::reverse(points);
    CHECK(f.render(draws, light) && f.atlas.reused == 2 && f.value() == 0 &&
          f.image.rgba[mid + 1] > .2f);
    points[1].intensity.y = 72;
    CHECK(f.render(draws, light) && f.atlas.reused == 2 && f.value() == 0 &&
          f.image.rgba[mid + 1] > .8f);
    light.local_shadows.tile_size   = 128;
    light.local_shadows.max_updates = 4;
    light.shadows = light.cascaded_shadows = true;
    // Exercise all 24 dirty faces alongside three sun views. Ten cubes fit in
    // the atlas, leaving four arbitrary slots available for spot projections.
    std::array<PointLight, 11> many;
    std::array<SpotLight, 4> spots;
    for (unsigned i = 0; i < many.size(); ++i) {
        many[i]          = lamp;
        many[i].light_id = {10 + i};
    }
    for (unsigned i = 0; i < spots.size(); ++i) {
        spots[i]          = cone;
        spots[i].light_id = {30 + i};
    }
    light.points = many;
    light.spots  = spots;
    CHECK(f.render(draws, light) && f.atlas.requested == 15 && f.atlas.updated == 4 &&
          f.atlas.faces == 24 && f.atlas.deferred == 11);
    if (f.app.stats().gpu_geometry) {
        CHECK(f.geometry.shadows[2].draws > 0 && f.geometry.local_shadows.objects > 0);
    }
    CHECK(f.render(draws, light) && f.atlas.faces == 24 && f.atlas.reused == 4);
    CHECK(f.render(draws, light) && f.atlas.faces == 14 && f.atlas.reused == 8);
    CHECK(f.render(draws, light) && f.atlas.faces == 2 && f.atlas.reused == 12);
    std::ranges::reverse(many);
    CHECK(f.render(draws, light) && f.atlas.reused == 14 && f.atlas.deferred == 1 &&
          !f.atlas.faces);
    auto last                         = f.app.stats().submitted;
    auto invalid                      = light;
    invalid.local_shadows.max_updates = 5;
    CHECK(!f.app.render(eye, draws, {}, invalid) && f.app.stats().submitted == last);
    invalid                         = light;
    invalid.local_shadows.tile_size = 192;
    CHECK(!f.app.render(eye, draws, {}, invalid));
    many[0].source_radius = -.1f;
    CHECK(!f.app.render(eye, draws, {}, light));
    many[0].source_radius = 0;
    CHECK(f.render(draws, light) && f.atlas.reused == 14);
    return 0;
}

int edges(Fixture& f, std::ostream* csv) {
    auto light                  = setup();
    light.local_shadows.filter  = LocalShadowFilter::soft;
    light.local_shadows.samples = 48;
    struct Sample {
        float t, size, radius;
        bool spot;
    };
    // Ratio to the corresponding unblocked image isolates visibility from
    // distance falloff, BRDF response and the spot cone. The scanline stops
    // before the primary ray hits the occluder itself.
    constexpr Sample cases[] = {
        {.5f, 0, 0, false},    {.5f, 0, 3, false},     {.5f, .11f, 0, false}, {.5f, .22f, 0, false},
        {.5f, .22f, 3, false}, {.25f, .22f, 0, false}, {.5f, .22f, 0, true}};
    std::array<int, std::size(cases)> widths{};
    if (csv) *csv << "case,light,blocker_fraction,source_radius,radius,x,gpu,reference\n";
    for (size_t i = 0; i < std::size(cases); ++i) {
        const auto [t, size, radius, isSpot] = cases[i];
        auto scene                           = panels(t);
        auto draws                           = f.app.upload_scene(scene);
        CHECK(draws.size() == 2);
        PathTracer tracer(scene, 2);
        auto point  = lamp;
        auto spot   = cone;
        spot.radius = point.radius = radius;
        spot.source_radius = point.source_radius = size;
        light.points                             = {&point, isSpot ? 0u : 1u};
        light.spots                              = {&spot, isSpot ? 1u : 0u};
        CHECK(f.render(draws, light));
        auto shadowed = f.image;
        auto row      = eye;
        row.focal_length *= f.image.height;
        auto reference = [&] {
            tracer.render(row, light, {f.image.width, 1, 137, 0, 1}, size > 0 ? 2048 : 1);
            return tracer.image(Layer::primary).pixels;
        };
        auto blocked       = reference();
        point.cast_shadows = spot.cast_shadows = false;
        CHECK(f.render(draws, light));
        auto clear = reference();
        int n = 0, trans = 0;
        double error = 0;
        for (uint32_t j = 0; j < f.image.width / 2; ++j) {
            const float x = (2.f * j + 1 - f.image.width) * 4 / row.focal_length;
            if (x < -1.35f) continue;
            const size_t index = 4 * (f.image.height / 2 * f.image.width + j);
            CHECK(clear[j].x > 0 && f.image.rgba[index] > 0);
            const auto ref = blocked[j].x / clear[j].x;
            const auto gpu = shadowed.rgba[index] / f.image.rgba[index];
            if (csv)
                *csv << i << ',' << (isSpot ? "spot" : "point") << ',' << t << ',' << size << ','
                     << radius << ',' << x << ',' << gpu << ',' << ref << '\n';
            widths[i] += gpu > .1f && gpu < .9f;
            trans += ref > .1f && ref < .9f;
            error += std::abs(ref - gpu);
            ++n;
        }
        CHECK(n > 0);
        std::cout << (isSpot ? "spot" : "point") << " at " << t << "  source " << size
                  << "  falloff " << radius << "  edge pixels GPU " << widths[i] << "  tracer "
                  << trans << "  visibility MAE " << error / n << '\n';
        CHECK(std::abs(widths[i] - trans) <= 2 + trans / 4 && error / n < .04);
    }
    CHECK(!widths[0] && !widths[1] && widths[2] > 0 && widths[3] > widths[2]);
    CHECK(widths[3] == widths[4] && widths[3] > widths[5] && widths[6] > 0);
    return 0;
}
int streaming(Fixture& f) {
    auto draws         = f.app.upload_scene(panels());
    auto light         = setup();
    auto point         = lamp;
    light.points       = {&point, 1};
    light.antialiasing = light.temporal_aa = true;
    CHECK(draws.size() == 2);
    // No readbacks between submissions. Exercise write/read dependencies,
    // retirement of resized atlases and opt-out while slots overlap.
    for (unsigned frame = 0; frame < 12; ++frame) {
        light.local_shadows.tile_size = frame < 4 ? 256 : 128;
        light.local_shadows.filter = frame == 7 ? LocalShadowFilter::off : LocalShadowFilter::soft;
        point.source_radius        = .08f;
        if (frame % 3) point.position.y += .05f;
        CHECK(f.app.poll(f.input) && f.app.render(eye, draws, {}, light));
        auto stats = f.app.stats().local_shadows;
        if (frame == 7)
            CHECK(!stats.requested && !stats.atlas_bytes);
        else
            CHECK(stats.requested == 1 && stats.reused == (frame > 0 && frame % 3 == 0));
    }
    std::vector<profile::Frame> frames;
    CHECK(f.app.drain_profiles(frames));
    CHECK(f.render(draws, light) && f.atlas.reused == 1 && f.value() == 0);
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    Fixture f;
    CHECK(f.app.open(321, 201, "Local light shadows", sandbox::programs));
    CHECK(f.app.enable_profiling(engine::profile::Detail::graph));
    CHECK(maps(f) == 0);
    CHECK(insideSource(f) == 0);
    CHECK(motion(f) == 0);
    CHECK(casters(f) == 0);
    CHECK(budget(f) == 0);
    std::ofstream csv;
    if (argc == 2) {
        csv.open(argv[1]);
        CHECK(csv);
    }
    CHECK(edges(f, argc == 2 ? &csv : nullptr) == 0);
    CHECK(streaming(f) == 0);
    CHECK(f.app.release_assets());
    return 0;
}
