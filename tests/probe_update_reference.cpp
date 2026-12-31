#include <algorithm>
#include <limits>

#include "path_test.h"

namespace {
using namespace test;
int lit() {
    ProbeRaySettings settings;
    std::vector<Vec3> rays(settings.grid.size() * 64, {0, 0, -1});
    Scene scene;
    auto& surface             = add(scene, -1, 6);
    surface.material.tint     = {.5f, .25f, .125f};
    surface.material.emission = 2;
    surface.material.emissive = {.3f, .1f, .5f};
    scene.panorama            = {1, 1, {{.25f, .75f, .5f}}};
    Lighting light            = dark();
    light.sun_radiance        = white * pi;
    light.environment         = 2;
    PathTracer tracer(scene, 2);
    tracer.render({}, light, center(), 1);
    const auto original = tracer.image().pixels;
    const auto direct   = tracer.light_probe_rays(settings, light, rays);
    const Vec3 expected =
        surface.material.tint * .96f + white * .01f;  // Normal incidence, GGX roughness 1.
    CHECK(close(direct[0].light, expected) && close(direct[0].distance, 1));
    CHECK(close(direct[0].emission, {1.3f, .6f, .75f}));
    CHECK(tracer.stats().samples == 1 && tracer.image().pixels == original);
    std::ranges::fill(rays, Vec3{0, 0, 1});
    auto sky = tracer.light_probe_rays(settings, light, rays);
    CHECK(sky[0].distance < 0 && close(sky[0].light, {.5f, 1.5f, 1}) && sky[0].emission == Vec3{});
    // No bounce from the sky at a hit until the feedback step.
    light.sun_radiance = {};
    std::ranges::fill(rays, Vec3{0, 0, -1});
    CHECK(tracer.light_probe_rays(settings, light, rays)[0].light == Vec3{});
    const PointLight primary{{0, 0, 1}, white * (5 * pi)};
    CHECK(close(tracer.light_probe_rays(settings, light, rays, primary)[0].light, expected));
    PointLight point{{0, 0, 1}, white * (4 * pi)};
    light.points = {&point, 1};
    CHECK(close(tracer.light_probe_rays(settings, light, rays)[0].light, expected));
    point.range = 2;
    CHECK(tracer.light_probe_rays(settings, light, rays)[0].light == Vec3{});
    light.points = {};
    SpotLight spot{{0, 0, 1}, white * (4 * pi), 0, {0, 0, -1}, .2f, .5f};
    light.spots = {&spot, 1};
    CHECK(close(tracer.light_probe_rays(settings, light, rays)[0].light, expected));
    spot.direction = {1, 0, 0};
    CHECK(tracer.light_probe_rays(settings, light, rays)[0].light == Vec3{});
    spot.direction     = {0, 0, -1};
    light.sun_radiance = white * pi;
    auto& blocker      = add(scene, .25f, .5f);
    blocker.ray_mask   = 2;
    auto value = [&] { return PathTracer(scene, 1).light_probe_rays(settings, light, rays)[0]; };
    CHECK(value().light == Vec3{});
    light.shadows = false;  // The sun respects the toggle. Local lights still test visibility.
    CHECK(close(value().light, expected));
    light.shadows        = true;
    blocker.cast_shadows = false;
    CHECK(close(value().light, expected * 2));
    blocker.cast_shadows = true;
    settings.mask        = 1;
    CHECK(close(value().light, expected * 2));
    settings.mask          = 255;
    blocker.material.alpha = {AlphaMode::mask, .1f, .5f};
    CHECK(close(value().light, expected * 2));
    scene.draws[0].material.unlit = true;
    CHECK(value().light == Vec3{} && value().emission == Vec3{} && close(value().distance, 1));
    settings.max_distance = .99f;
    CHECK(value().distance < 0);
    rays.pop_back();
    CHECK(rejects([&] { tracer.light_probe_rays(settings, light, rays); }));
    return 0;
}

int grazing() {
    Scene scene;
    add(scene, -.5f);
    auto lighting = dark();
    // The tilted normal faces away from the sun. At the tangent plane the
    // geometric response is nonzero, so an abrupt normal flip would be visible.
    lighting.sun_direction = {.96f, 0, .28f};
    lighting.sun_radiance  = white * pi;
    ProbeRaySettings settings;
    std::vector<Vec3> rays(settings.grid.size() * 64, {-.8f, 0, -.6f});
    auto sample = [&](float cosine) {
        const float tangent = std::sqrt(1 - cosine * cosine);
        for (auto& v : scene.meshes[0].vertices) {
            v.normal[0] = -.6f * tangent + .8f * cosine;
            v.normal[2] = .8f * tangent + .6f * cosine;
        }
        return PathTracer(scene, 1).light_probe_rays(settings, lighting, rays).front().light;
    };
    const auto face = sample(-.00001f);
    CHECK(face.x > .25f);
    CHECK(close(sample(.00001f), face, .000002f));
    CHECK(close(sample(.0125f), face * .5f));
    CHECK(close(sample(.026f), {}));
    return 0;
}

int feedback() {
    Scene scene;
    auto& surface             = add(scene, -.25f);
    surface.material.tint     = {.5f, .25f, .125f};
    surface.material.emissive = {.8f, .1f, .25f};
    ProbeRaySettings cfg;
    std::vector<Probe> probes(cfg.grid.size());
    for (auto& p : probes) {
        for (auto& l : p.light)
            l = {{2, 0, 0}, {0, 3, 0}, {0, 0, 4}};
        for (auto& m : p.distance)
            m = {2, 4};
    }
    const ProbeVolume prior(cfg.grid, probes);
    const auto light = dark();
    std::vector<Vec3> rays(cfg.grid.size() * 64, {0, 0, -1});
    auto replay = [&](const ProbeVolume* history) {
        return PathTracer(scene, 1).light_probe_rays(cfg, light, rays, {}, history).front();
    };
    CHECK(replay(nullptr).light == Vec3{});
    const auto r = replay(&prior);
    CHECK(close(r.light, {.96f, .72f, .48f}) && r.emission == surface.material.emissive);
    for (auto& p : probes)
        for (auto& m : p.distance)
            m = {};
    const ProbeVolume blocked(cfg.grid, probes);
    CHECK(replay(&blocked).light == Vec3{});
    surface.material.metallic = 1;
    CHECK(replay(&prior).light == Vec3{});
    surface.material.metallic = 0;
    surface.material.tint     = white * 8;
    CHECK(close(replay(&prior).light, {1.92f, 2.88f, 3.84f}));
    surface.material.unlit = true;
    CHECK(replay(&prior).light == Vec3{} && replay(&prior).emission == Vec3{});
    surface.material.unlit = false;
    surface.position.z     = -1;
    CHECK(replay(&prior).light == Vec3{});  // Outside the probe grid.
    surface.position.z = 2;
    CHECK(replay(&prior).distance < 0 && replay(&prior).light == Vec3{});
    cfg.grid.spacing = 2;
    CHECK(rejects([&] { replay(&prior); }));
    return 0;
}

int blend() {
    ProbeRaySettings s;
    const size_t n = s.grid.size() * 64;
    std::vector<ProbeRadiance> data(n, {{2, 0, 0}, -1});
    const auto first = blend_probe_rays(s, data);
    for (const auto& probe : first->data()) {
        for (const auto& c : probe.light)
            CHECK(close(c.sky, {2, 0, 0}) && c.bounce == Vec3{} && c.emitters == Vec3{});
        for (const auto& d : probe.distance)
            CHECK(close(d.mean, 2) && close(d.square, 4));
    }
    ++s.pass;
    std::ranges::fill(data, ProbeRadiance{{0, 1, 0}, .5f, {0, 0, 3}});
    auto second = blend_probe_rays(s, data, {}, first.get(), 3);
    for (const auto& probe : second->data()) {
        for (const auto& c : probe.light)
            CHECK(close(c.sky, {1.94f, 0, 0}) && close(c.bounce, {0, .03f, 0}) &&
                  close(c.emitters, {0, 0, .09f}));
        for (const auto& d : probe.distance)
            CHECK(close(d.mean, 1.955f) && close(d.square, 3.8875f));
    }
    CHECK(close(first->data()[0].light[0].sky, {2, 0, 0}));
    s.grid.origin.x = 1;
    CHECK(rejects([&] { blend_probe_rays(s, data, {}, first.get()); }));
    std::vector<Vec3> incomplete(n, {0, 0, 1});
    CHECK(rejects([&] { blend_probe_rays(s, data, incomplete); }));
    data.front().light.x = std::numeric_limits<float>::quiet_NaN();
    CHECK(rejects([&] { blend_probe_rays(s, data); }));
    data.pop_back();
    CHECK(rejects([&] { blend_probe_rays(s, data); }));
    return 0;
}
}  // namespace
int main() {
    return lit() || grazing() || feedback() || blend();
}
