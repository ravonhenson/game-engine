#include <algorithm>
#include <limits>

#include "probe_ray_scene.h"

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

int placement() {
    using enum ProbeState;
    auto cfg   = placementGrid();
    auto scene = placementScene();
    const PathTracer tracer(scene, 3);
    const auto cells = tracer.place_probes(cfg);
    CHECK(cells.size() == 20);
    auto volume = tracer.fill_probes(cfg.grid, dark(), {2, 156, 0, true});
    CHECK(volume->counts() == ProbeCounts{8, 8, 4});
    CHECK(wallTransfer(*volume) == 0);
    for (size_t i = 0; i < cells.size(); i += 5) {
        CHECK(cells[i].state == inactive && cells[i].offset == Vec3{});
        CHECK(cells[i + 1] == ProbePlacement{} && cells[i + 3] == ProbePlacement{});
        CHECK(cells[i + 2].state == relocated && close(cells[i + 2].offset, {-.145f, 0, 0}, .001f));
        CHECK(cells[i + 4].state == relocated &&
              close(cells[i + 4].offset, {-.0045f, 0, 0}, .0005f));
        for (auto l : volume->data()[i].light)
            CHECK(l.total() == Vec3{});
        for (auto d : volume->data()[i].distance)
            CHECK(d.mean == 0 && d.square == 0);
    }
    for (size_t i = 0; i < cells.size(); ++i)
        CHECK(volume->data()[i].placement == cells[i] && cells[i].well_formed());
    std::vector<Vec3> dirs(cells.size() * 64, {1, 0, 0});
    CHECK(close(tracer.trace_probe_rays(cfg, dirs)[128].distance, .075f));
    CHECK(close(tracer.trace_probe_rays(cfg, dirs, cells)[128].distance, .12f, .001f));
    const auto lit = tracer.light_probe_rays(cfg, dark(), dirs, {}, nullptr, cells);
    CHECK(lit[0].emission == Vec3{} && lit[128].emission == Vec3{0, 1, 0});
    auto bad = cells;
    bad.pop_back();
    CHECK(rejects([&] { tracer.trace_probe_rays(cfg, dirs, bad); }));
    CHECK(rejects([&] { tracer.light_probe_rays(cfg, dark(), dirs, {}, nullptr, bad); }));
    CHECK(rejects([&] { blend_probe_rays(cfg, lit, {}, nullptr, 1, bad); }));
    bad             = cells;
    bad[0].offset.x = .25f;
    CHECK(rejects([&] { blend_probe_rays(cfg, lit, {}, nullptr, 1, bad); }));
    // A new lighting pattern or a short lighting range must not perturb placement.
    ++cfg.pass;
    ++cfg.seed;
    cfg.max_distance = .01f;
    CHECK(PathTracer(scene, 1).place_probes(cfg) == cells);
    cfg.mask     = 2;
    auto visible = tracer.place_probes(cfg);
    for (size_t i = 0; i < cells.size(); ++i)
        CHECK(visible[i] == (i % 5 == 2 ? cells[i] : ProbePlacement{}));
    // The proposed exit clears another wall on its far side. A point test
    // there alone would miss the crossing.
    auto extra       = scene.draws[1];
    extra.scale.x    = .005f;
    extra.position.x = -.05f;
    scene.draws.push_back(extra);
    CHECK(PathTracer(scene, 1).place_probes(cfg)[2].state == inactive);
    // The intervening surface can be closer to the exit than a single
    // offset quantization step.
    scene.draws.back().scale.x    = .0001f;
    scene.draws.back().position.x = -.0257f;
    CHECK(PathTracer(scene, 1).place_probes(cfg)[2].state == inactive);
    scene.draws.back().material.alpha = {AlphaMode::blend, .8f, .5f};
    CHECK(PathTracer(scene, 1).place_probes(cfg) == visible);
    scene.draws.back().material.alpha = {AlphaMode::mask, .2f, .5f};
    CHECK(PathTracer(scene, 1).place_probes(cfg) == visible);
    // A clear sweep through the first exit is insufficient inside two solids.
    const PathTracer nested(overlappingSolids(), 1);
    cfg.mask = 6;
    CHECK(nested.place_probes(cfg)[2].state == relocated);
    cfg.mask = 7;
    CHECK(nested.place_probes(cfg)[2].state == inactive);
    // A lone open sheet can push away on either side. A narrow gap can't
    // fit a probe without crossing one of the two sheets.
    Scene sheet;
    add(sheet, .02f, 8);
    ProbeRaySettings settings;
    auto first = [&] { return PathTracer(sheet, 1).place_probes(settings).front(); };
    CHECK(first() == ProbePlacement{});  // Already in free space.
    sheet.draws[0].position.z = .0005f;
    CHECK(first().state == relocated && close(first().offset, {0, 0, -.0045f}, .0005f));
    sheet.draws[0].position.z = -.0005f;
    CHECK(first().state == relocated && close(first().offset, {0, 0, .0045f}, .0005f));
    add(sheet, .0005f, 8);
    CHECK(first().state == inactive);
    return 0;
}

int response() {
    using Kind = ProbeChange::Kind;
    ProbeRaySettings s;
    s.grid.counts    = {11, 2, 2};
    const auto count = s.grid.size();
    std::vector<ProbeRadiance> rays(count * 64, {{2, 0, 0}, -1});
    const auto first = blend_probe_rays(s, rays);
    std::ranges::fill(rays, ProbeRadiance{{0, 1, 0}, .5f});
    ProbeChanges all;
    all.everywhere(Kind::moving_light);
    CHECK(all.global().sources == 2 && all.limits({}, 1).sources == 2);
    all.everywhere(Kind::lighting);
    CHECK(all.global().sources == 0 && all.limits({}, 1).sources == 0);
    ProbeChanges changes;
    changes.include({{0, 0, 0}, {0, 0, 0}, Kind::lighting});
    changes.include({{5, 0, 0}, {5, 0, 0}, Kind::moving_light});
    changes.include({{10, 0, 0}, {10, 0, 0}, Kind::geometry});
    auto next       = blend_probe_rays(s, rays, {}, first.get(), 2, {}, changes);
    const auto data = next->data();
    CHECK(data[0].samples.light == 1 && data[0].samples.distance == ProbeHistoryLength::limit);
    CHECK(close(data[0].distance[0].mean, 1.955f) && close(data[0].light[0].total(), {0, 1, 0}));
    // Only reflected light follows the finite moving lamp. The old sky
    // keeps 97% history even with this deliberately different observation.
    CHECK(data[5].samples.light == 3 && data[5].samples.sources == ProbeHistoryLength::limit);
    CHECK(close(data[5].light[0].total(), {1.94f, 1.f / 3, 0}));
    CHECK(data[10].samples.distance == 1 && close(data[10].distance[0].mean, .5f));
    ProbeChanges steady;
    steady.adaptive = true;
    for (unsigned i = 1; i <= 45; ++i) {
        next                 = blend_probe_rays(s, rays, {}, next.get(), 2, {}, steady);
        const float fast     = std::min(float(i), ProbeHistoryLength::recovery_frames);
        const float expected = 2.f + (fast - 1) * .5f + (i - fast);
        CHECK(close(next->data()[0].samples.light, std::min(expected, ProbeHistoryLength::limit)));
        CHECK(close(next->data()[0].samples.sources, std::min(1.f + i, ProbeHistoryLength::limit)));
        CHECK(close(next->data()[5].samples.light,
                    std::min(3.f + .5f * fast + (i - fast), ProbeHistoryLength::limit)));
        CHECK(close(next->data()[10].distance[0].mean, .5f));
    }
    s.grid            = ProbeGrid::around({}, 1, s.grid.counts, 1);
    const auto single = blend_probe_rays(s, rays, {}, nullptr, 2, {}, steady);
    CHECK(single->data()[0].samples.light == 1 && single->data()[0].samples.distance == 1 &&
          single->data()[0].samples.sources == 1);
    for (unsigned i = 0; i < 100; ++i) {
        const Vec3 center{float(20 + i * 6), 0, 0};
        changes.include({center, center, Kind::geometry});
    }
    CHECK(changes.regions().size() == ProbeChanges::capacity);
    for (unsigned i = 0; i < 100; ++i)
        CHECK(changes.limits({float(20 + i * 6), 0, 0}, 1).distance == 0);
    CHECK(rejects([&] { changes.include({{3, 0, 0}, {}, Kind::geometry}); }));
    CHECK(rejects([&] { changes.include({{}, {}, static_cast<Kind>(100)}); }));
    return 0;
}

int scaledResponse() {
    using Kind          = ProbeChange::Kind;
    constexpr auto full = ProbeHistoryLength::limit;
    ProbeChanges changes;
    changes.illumination(Kind::moving_light, .01f);
    CHECK(changes.global().light == full);
    changes.illumination(Kind::moving_light, .25f);
    CHECK(changes.global().light == 11 && changes.global().sources == full);
    changes.include({{}, {}, Kind::moving_geometry, 0, 1.f / 32});
    const auto fine = changes.limits({}, 1), coarse = changes.limits({}, 8);
    CHECK(fine.light == 11 && fine.distance == 7 && fine.sources == 7);
    CHECK(coarse.light == 11 && coarse.distance == full && coarse.sources == full);
    CHECK(changes.limits({3, 0, 0}, 1).distance == full);
    ProbeChanges blocker;
    blocker.include({{}, {1, 1, 1}, Kind::moving_geometry, 0, .125f});
    CHECK(blocker.limits({}, 1).light == 3);
    CHECK(blocker.limits({3, 0, 0}, 1).light == 15);
    CHECK(blocker.limits({}, 2).light == 15);
    CHECK(blocker.limits({}, 4).light == full && blocker.limits({}, 4).distance == 7);
    // A large luminous wall can be seen beyond the two-cell padding.
    // Repainting it invalidates the old glow there. A light with the
    // same bounds only changes the reflected signal.
    ProbeChanges repaint, direct;
    repaint.include({{}, {4, 3, 0}, Kind::shading});
    direct.include({{}, {4, 3, 0}, Kind::direct_light});
    const auto visible = repaint.limits({2, 2, 6}, 1);
    CHECK(visible.light == 1 && visible.sources == 0 && visible.distance == full);
    CHECK(repaint.limits({2, 2, 8}, 1).sources == full);
    CHECK(direct.limits({2, 2, 6}, 1).sources == full);
    ProbeChanges lamp;
    lamp.include({{}, {}, Kind::moving_light, 0, 1.f / 32});
    CHECK(lamp.limits({}, 1).light == 15 && lamp.limits({}, 2).light == 31 &&
          lamp.limits({}, 4).light == full && lamp.limits({}, 1).sources == full);
    lamp.include({{}, {}, Kind::moving_light, .5f});
    CHECK(lamp.limits({}, 1).light == 5);
    lamp.illumination(Kind::lighting, 1);
    CHECK(lamp.limits({}, 1).light == 0 && lamp.limits({}, 1).sources == full);
    CHECK(rejects([&] { changes.include({{}, {}, Kind::moving_light, -1}); }));
    CHECK(rejects([&] { changes.everywhere(Kind::shading, 1.1f); }));
    CHECK(rejects([&] {
        changes.include(
            {{}, {}, Kind::moving_geometry, 0, std::numeric_limits<float>::quiet_NaN()});
    }));
    // Constant speed across the entire capture. No settling interval or
    // changing random directions can hide the expected sample weights.
    ProbeRaySettings s;
    s.grid = ProbeGrid::around({}, 1, {2, 2, 2}, 4);
    std::vector<ProbeRadiance> rays(64 * s.grid.size(), {{}, .25f});
    ProbeChanges moving;
    moving.illumination(Kind::moving_light, 0, 1.f / 32);
    std::shared_ptr<const ProbeVolume> prior;
    for (unsigned i = 0; i < 80; ++i) {
        for (auto& ray : rays)
            ray.light = {float(i) / 80, 0, 0};
        prior = blend_probe_rays(s, rays, {}, prior.get(), 1, {}, moving);
        for (unsigned l = 0; l < 4; ++l) {
            const auto& p  = prior->data()[l * s.grid.cells_per_level()];
            const auto age = std::min(full, float(i + 1));
            CHECK(close(p.samples.light, std::min(age, float(16u << l))));
            CHECK(p.samples.sources == age && p.samples.distance == age);
            CHECK(p.samples.recovery == (i && l < 2 ? ProbeHistoryLength::recovery_frames : 0));
        }
    }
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
                  close(c.emitters, {0, 0, .09f}) && close(c.sky_occlusion, .03f));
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
    return lit() || grazing() || feedback() || response() || scaledResponse() || blend() ||
           placement();
}
