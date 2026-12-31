#include <algorithm>
#include <limits>
#include <string_view>

#include "engine/engine.h"
#include "probe_ray_scene.h"
#include "styles.h"

namespace {
using namespace test;
bool pass(const Engine& app, std::string_view name) {
    const auto graph = app.inspect_graph();
    return std::ranges::any_of(graph.plan.steps,
                               [&](const auto& step) { return step.name == name; });
}
// The hit shader reads history by device address. Check the compiled
// dependency explicitly, including when the control delays that read.
bool validHistoryReads(const Engine& app) {
    using namespace engine::graph;
    const auto plan  = app.inspect_graph().plan;
    const auto stats = app.stats().probe_rays;
    const auto prior =
        std::ranges::find(plan.resources, "Previous diffuse probes", &Resource::name);
    if (!stats.history_submission) return prior == plan.resources.end();
    if (prior == plan.resources.end() || prior->initial != Access::computeWrite) return false;
    const auto id    = static_cast<ResourceId>(prior - plan.resources.begin());
    const auto first = stats.feedback_enabled ? "Light probe hits" : "Blend probe volume";
    unsigned reads   = 0;
    bool visible     = false;
    for (const auto& step : plan.steps) {
        for (auto use : step.uses)
            if (use.resource == id) {
                if (use.access != Access::computeRead ||
                    step.name != (reads ? "Blend probe volume" : first))
                    return false;
                ++reads;
            }
        for (auto barrier : step.barriers)
            if (barrier.resource == id) {
                // The graph can also repeat the original write dependency
                // for a later buffer consumer. The first read must be covered.
                if (barrier.before != Access::computeWrite || barrier.after != Access::computeRead)
                    return false;
                if (step.name == first) visible = true;
            }
    }
    return reads == (stats.feedback_enabled ? 2u : 1u) && visible;
}
float error(Vec3 a, Vec3 b) {
    if (!std::isfinite(a.x + a.y + a.z + b.x + b.y + b.z)) return 1.e10f;
    return std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z)});
}
bool same(const ProbeVolume& a, const ProbeVolume& b, float tolerance = .00002f) {
    if (a.grid() != b.grid()) return false;
    float light = 0, moment = 0;
    for (size_t i = 0; i < a.data().size(); ++i) {
        const auto& x = a.data()[i];
        const auto& y = b.data()[i];
        for (size_t k = 0; k < x.light.size(); ++k) {
            const auto& p = x.light[k];
            const auto& q = y.light[k];
            light         = std::max({light, error(p.sky, q.sky), error(p.bounce, q.bounce),
                                      error(p.emitters, q.emitters)});
        }
        for (size_t k = 0; k < x.distance.size(); ++k) {
            const auto p = x.distance[k], q = y.distance[k];
            moment = std::max({moment, std::abs(p.mean - q.mean), std::abs(p.square - q.square)});
        }
    }
    std::cout << "Max texel errors  light " << light << "  moments " << moment << '\n';
    return light < tolerance && moment < tolerance;
}

auto image(std::array<uint8_t, 4> pixel, assets::TextureUse type, bool compressed = false) {
    auto map = std::make_shared<assets::PreparedImage>();
    std::array<uint8_t, 64> pixels;
    for (size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = pixel[i % 4];
    map->texture = assets::prepare_texture(4, 4, type, pixels, compressed);
    return map;
}

int parity(Engine& app) {
    auto scene = rayScene();
    using enum assets::TextureUse;
    assets::PreparedMaps maps{};
    maps[0] = image({255, 0, 255, 255}, color, true);
    maps[1] = image({195, 128, 236, 255}, normal, true);
    maps[2] = image({0, 190, 162, 255}, data);
    maps[3] = image({0, 0, 0, 255}, data);  // Baked AO has no influence on traced visibility.
    maps[4] = image({0, 255, 0, 255}, color);
    for (auto& v : scene.meshes[0].vertices) {
        v.color[0]   = 135;
        v.tangent[0] = 1;
        v.tangent[3] = -1;
    }
    auto& m                              = scene.draws[1].material;
    m.texture                            = scene.add_texture(maps);
    m.vertex_colors                      = true;
    m.metallic                           = .45f;
    m.emissive                           = {.25f, .65f, .1f};
    m.emission                           = .33f;
    m.tint                               = {1, .45f, .6f};
    m.normal_scale                       = .75f;
    scene.draws[2].material.texture      = m.texture;
    scene.draws[2].material.emission     = .7f;
    scene.draws[2].material.normal_scale = .6f;
    auto settings                        = raySettings();
    settings.grid.spacing                = .53f;
    auto draws                           = app.upload_scene(scene);
    CHECK(draws.size() == 4);
    ProbeRayCapture paths;
    ProbeUpdateCapture result;
    ProbeUpdate update{false, &result};
    ProbeRayRequest request{settings, &paths, &update};
    auto lighting          = dark();
    lighting.antialiasing  = false;
    lighting.probe_rays    = &request;
    lighting.light_mode    = LightMode::clustered;
    lighting.sun_direction = {.2f, .1f, 1};
    lighting.sun_radiance  = {.8f, .2f, .4f};
    const PointLight primary{{0, 1, .5f}, {.4f, .8f, 1.2f}, 6};
    std::array points{PointLight{{-.4f, .5f, .15f}, {1, .9f, .8f}, 3.7f, {}, .3f},
                      PointLight{{1, 1, -1.9f}, {.1f, .8f, .25f}, 0, {}, .4f}};
    std::array spots{SpotLight{{-.6f, -.3f, .3f}, {7, 3, 1}, 5, {.2f, 0, -1}, .4f, 1.1f, {}, .2f}};
    lighting.points = points;
    lighting.spots  = spots;
    auto run        = [&] { return app.render({}, draws, primary, lighting); };
    CHECK(run());
    CHECK(pass(app, "Trace probe rays") && pass(app, "Light probe hits") &&
          pass(app, "Blend probe volume") && pass(app, "Read probe lighting"));
    auto first = app.stats();
    CHECK(first.probe_rays.updated && first.probe_rays.update_readback &&
          first.probe_rays.readback && first.probe_rays.history_submission == 0 &&
          first.probe_rays.volume_bytes == settings.grid.size() * sizeof(Probe));
    CHECK(!first.uploads.probe_volumes && result.volume && validHistoryReads(app));
    auto verify = [&](const ProbeVolume* previous) -> bool {
        PathTracer reference(scene, 4);
        auto expected = reference.light_probe_rays(request.settings, lighting, paths.directions,
                                                   primary, previous);
        if (result.rays.size() != expected.size() || paths.hits.size() != expected.size())
            return false;
        float light = 0, emission = 0, distance = 0;
        unsigned lit = 0, emitting = 0;
        for (size_t i = 0; i < expected.size(); ++i) {
            const auto& a = result.rays[i];
            const auto& b = expected[i];
            if (a.distance != paths.hits[i].distance) return false;
            distance = std::max(distance, std::abs(a.distance - b.distance));
            light    = std::max(light, error(a.light, b.light));
            emission = std::max(emission, error(a.emission, b.emission));
            lit += a.light != Vec3{};
            emitting += a.emission != Vec3{};
        }
        std::cout << expected.size() << " rays  lit " << lit << "  emissive " << emitting
                  << "  max errors  light " << light << "  emission " << emission << "  depth "
                  << distance << '\n';
        auto replay =
            blend_probe_rays(request.settings, result.rays, paths.directions, previous, 3);
        return lit > 50 && emitting > 50 && light < .00012f && emission < .00001f &&
               distance < .00004f && same(*replay, *result.volume);
    };
    CHECK(verify(nullptr));
    auto prior = result.volume;
    ++request.settings.pass;
    lighting.sun_radiance            = {};
    lighting.points                  = {};
    scene.draws[1].material.emission = draws[1].material.emission = 1.45f;
    CHECK(run() && verify(prior.get()));
    CHECK(app.stats().probe_rays.history_submission == first.submitted && validHistoryReads(app));
    ++request.settings.pass;
    request.settings.mask = 2;
    CHECK(run() && !app.stats().probe_rays.history_submission && verify(nullptr));
    CHECK(app.release_assets());
    return 0;
}

int grazing(Engine& app) {
    Scene scene;
    add(scene, -.5f);
    const Vec3 n{-.6f, 0, .8f};
    for (auto& v : scene.meshes[0].vertices) {
        v.position[0] *= 4;
        v.position[1] *= 4;
        v.normal[0] = n.x;
        v.normal[2] = n.z;
    }
    auto draws = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    ProbeRayCapture paths;
    ProbeUpdateCapture out;
    ProbeUpdate update{true, &out};
    ProbeRayRequest query{raySettings(), &paths, &update};
    auto lighting          = dark();
    lighting.sun_direction = {.96f, 0, .28f};
    lighting.sun_radiance  = white * pi;
    lighting.probe_rays    = &query;
    CHECK(app.render({}, draws, {}, lighting));
    auto cpu = PathTracer(scene, 2).light_probe_rays(query.settings, lighting, paths.directions);
    CHECK(out.rays.size() == cpu.size());
    size_t partial = 0;
    for (size_t i = 0; i < cpu.size(); ++i) {
        CHECK(close(cpu[i].light, out.rays[i].light, .00002f));
        const float cosine = -dot(paths.directions[i], n);
        if (paths.hits[i].hit() && cosine > .002f && cosine < .023f) {
            CHECK(out.rays[i].light.x > 0 && out.rays[i].light.x < .3f);
            ++partial;
        }
    }
    CHECK(partial > 3);
    CHECK(app.release_assets());
    return 0;
}

int blockers(Engine& app) {
    Scene scene;
    add(scene, -1, 3);
    auto& blocker             = add(scene, 1, 5);
    blocker.ray_mask          = 2;
    blocker.material.unlit    = true;
    blocker.material.emission = 4;  // Unlit surfaces never emit to the probes.
    auto draws                = app.upload_scene(scene);
    CHECK(draws.size() == 2);
    ProbeRayCapture hits;
    ProbeUpdateCapture output;
    ProbeUpdate update{true, &output};
    ProbeRayRequest request{raySettings(), &hits, &update};
    auto lighting = dark();
    PointLight source{{0, 0, 2}, {0, 30, 0}};
    lighting.points       = {&source, 1};
    lighting.sun_radiance = {2, 0, 0};
    lighting.probe_rays   = &request;
    auto measure          = [&](bool sun, bool point) {
        draws[1].material.alpha = blocker.material.alpha;
        draws[1].cast_shadows   = blocker.cast_shadows;
        draws[1].position       = blocker.position;
        if (!app.render({}, draws, {}, lighting)) return false;
        const auto expected =
            PathTracer(scene, 2).light_probe_rays(request.settings, lighting, hits.directions);
        size_t receivers = 0;
        for (size_t i = 0; i < expected.size(); ++i) {
            const auto& o = output.rays[i];
            if (o.emission != Vec3{} || !close(o.light, expected[i].light, .00002f)) return false;
            if (hits.hits[i].draw_index != 0) continue;
            ++receivers;
            if ((o.light.x > 0) != sun || (o.light.y > 0) != point) return false;
        }
        return receivers > 500;
    };
    CHECK(measure(false, false));  // Behind the camera, in front of both lights.
    lighting.shadows = false;
    CHECK(measure(true, false));
    lighting.shadows     = true;
    blocker.cast_shadows = false;
    CHECK(measure(true, true));
    blocker.cast_shadows  = true;
    request.settings.mask = 1;
    CHECK(measure(true, true));
    request.settings.mask  = 255;
    blocker.material.alpha = {AlphaMode::mask, .1f, .5f};
    CHECK(measure(true, true));
    blocker.material.alpha = {};
    blocker.position.z     = 3;
    CHECK(measure(false, true));  // The point light's visibility segment ends before the blocker.
    CHECK(app.release_assets());
    return 0;
}

int posed(Engine& app) {
    // Use two joint rotations of the same primitive. Rigidly weight the
    // vertices so the independent reference can use plain world matrices.
    Scene scene;
    auto& body         = add(scene, 0);
    body.material.tint = {.4f, .5f, .2f};
    const auto draws   = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    const std::array models{InstanceModel{draws.front(), draws.front(), 0, 2, 10}};
    const std::array actors{Instance{{-1.2f, 0, -1.8f}, 0, 0, 0, 1, {25}},
                            Instance{{1.2f, 0, -1.8f}, 0, 0, 1, 1, {26}}};
    std::array poses{model_matrix({}, {1, 1, 1}, .61f), model_matrix({}, {1, 1, 1}, -.38f)};
    InstanceScene population{models, actors, poses, 1};
    ProbeRayCapture paths;
    ProbeUpdateCapture output;
    ProbeUpdate update{false, &output};
    ProbeRayRequest request{raySettings(), &paths, &update};
    auto lighting          = dark();
    lighting.probe_rays    = &request;
    lighting.sun_direction = {.55f, .05f, 1};
    lighting.sun_radiance  = white * 3;
    lighting.shadows       = false;
    for (int frame = 0; frame < 4; ++frame) {
        if (frame == 2) {
            poses[1] = model_matrix({}, {1, 1, 1}, .53f);
            if (app.stats().gpu_geometry) lighting.geometry = GeometryMode::gpu;
        }
        const auto previous = output.volume;
        CHECK(app.render({}, {}, {}, lighting, nullptr, population));
        auto frozen = scene;
        frozen.draws.clear();
        for (const auto& actor : actors) {
            auto d         = body;
            d.world_matrix = affine::compose(model_matrix(actor.position, {1, 1, 1}, actor.yaw),
                                             poses[actor.pose]);
            frozen.draws.push_back(d);
        }
        auto reference =
            PathTracer(std::move(frozen), 2)
                .light_probe_rays(request.settings, lighting, paths.directions, {}, previous.get());
        unsigned lit = 0;
        CHECK(reference.size() == output.rays.size());
        for (size_t i = 0; i < reference.size(); ++i) {
            CHECK(close(reference[i].light, output.rays[i].light, .00002f));
            lit += reference[i].light.x > 0;
        }
        CHECK(lit > 200 && app.stats().probe_rays.posed_meshes == 2);
        CHECK(app.stats().probe_rays.skinned_vertices == (frame < 2 ? 8u : 4u));
        ++request.settings.pass;
    }
    CHECK(app.release_assets());
    return 0;
}

int history(Engine& app) {
    Scene scene;
    auto& lamp             = add(scene, -1.25f, 5);
    lamp.material.emissive = {1, .5f, .1f};
    auto draws             = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    ProbeUpdateCapture capture;
    ProbeUpdate update{false, &capture};
    ProbeRayRequest request{raySettings(), nullptr, &update};
    auto lighting         = dark();
    lighting.probe_rays   = &request;
    lighting.shadows      = false;
    lighting.antialiasing = lighting.temporal_aa = true;
    auto run = [&] { return app.render({}, draws, {}, lighting); };
    CHECK(run() && !app.stats().probe_rays.history_submission);
    const auto cold = capture.volume;
    CHECK(cold && !app.stats().probe_rays.readback && app.stats().probe_rays.update_readback);
    CHECK(!pass(app, "Read probe hits") && pass(app, "Read probe lighting"));
    const auto uploads         = app.stats().uploads.bytes;
    update.readback            = nullptr;
    draws[0].material.emissive = {};
    // Keep the pattern fixed. After the lamp goes out the exact response is
    // 0.97^N for every texel, irrespective of the number of slots.
    constexpr int frames = 14;
    for (int i = 0; i < frames - 1; ++i) {
        const auto last = app.stats().submitted;
        CHECK(run());
        const auto stats = app.stats();
        CHECK(stats.probe_rays.updated && !stats.probe_rays.update_readback);
        CHECK(stats.probe_rays.history_submission == last &&
              app.inspect_graph().previous_temporal == last);
        CHECK(!pass(app, "Read probe hits") && !pass(app, "Read probe lighting"));
        CHECK(uploads == stats.uploads.bytes);
        if (i >= 3)
            CHECK(!stats.probe_rays.descriptors_updated && !stats.probe_rays.built_top &&
                  !stats.probe_rays.surface_bytes_written);
    }
    update.readback = &capture;
    CHECK(run());
    float brightest = 0;
    for (size_t i = 0; i < cold->data().size(); ++i)
        for (size_t k = 0; k < cold->data()[i].light.size(); ++k) {
            const auto a = cold->data()[i].light[k].emitters;
            const auto b = capture.volume->data()[i].light[k].emitters;
            brightest    = std::max(brightest, a.x);
            CHECK(close(b, a * std::pow(.97f, float(frames)), .00001f));
        }
    CHECK(brightest > .85f);
    const auto before = app.stats().submitted;
    const auto saved  = capture.volume;
    lighting.probes   = saved;
    CHECK(!run());
    lighting.probes.reset();
    lighting.environment = std::numeric_limits<float>::quiet_NaN();
    CHECK(!run());
    lighting.environment       = 0;
    draws[0].material.metallic = std::numeric_limits<float>::infinity();
    CHECK(!run());
    draws[0].material.metallic = 0;
    CHECK(app.stats().submitted == before && capture.volume == saved);
    app.reset_history();  // Camera cuts discard screen history only.
    CHECK(run() && !app.inspect_graph().previous_temporal &&
          app.stats().probe_rays.history_submission == before);
    update.reset_history = true;
    CHECK(run() && !app.stats().probe_rays.history_submission &&
          !app.inspect_graph().previous_temporal);
    for (auto& p : capture.volume->data())
        for (auto& l : p.light)
            CHECK(l.total() == Vec3{});
    update.reset_history = false;
    CHECK(run() && app.stats().probe_rays.history_submission &&
          app.inspect_graph().previous_temporal);
    update.feedback = false;
    CHECK(run() && !app.stats().probe_rays.history_submission &&
          !app.stats().probe_rays.feedback_enabled && !app.inspect_graph().previous_temporal);
    CHECK(run() && app.stats().probe_rays.history_submission &&
          app.inspect_graph().previous_temporal);
    CHECK(validHistoryReads(app));
    update.feedback = true;
    CHECK(run() && !app.stats().probe_rays.history_submission &&
          app.stats().probe_rays.feedback_enabled && !app.inspect_graph().previous_temporal);
    CHECK(validHistoryReads(app));
    request.settings.grid.origin.x += .5f;
    CHECK(run() && !app.stats().probe_rays.history_submission &&
          !app.inspect_graph().previous_temporal);
    ++request.settings.seed;
    CHECK(run() && !app.stats().probe_rays.history_submission);
    request.settings.max_distance = .2f;
    CHECK(run() && !app.stats().probe_rays.history_submission);
    ++request.settings.grid.counts[2];
    CHECK(run() && !app.stats().probe_rays.history_submission);
    CHECK(capture.volume->data().size() == request.settings.grid.size());
    request.update = nullptr;
    CHECK(run() && !app.stats().probe_rays.updated && !pass(app, "Blend probe volume"));
    request.update = &update;
    CHECK(run() && !app.stats().probe_rays.history_submission);
    CHECK(app.release_assets());
    lighting.environment = 1;
    ProbeRayCapture skyPaths;
    request.readback = &skyPaths;
    CHECK(app.render({}, {}, {}, lighting));
    PathTracer reference({}, 1);
    for (size_t i = 0; i < skyPaths.directions.size(); ++i)
        CHECK(close(capture.rays[i].light, reference.sky(skyPaths.directions[i]), .00007f));
    CHECK(!app.stats().probe_rays.history_submission && !app.stats().probe_rays.instances);
    float sky = 0;
    for (auto& p : capture.volume->data()) {
        for (auto& l : p.light) {
            CHECK(l.bounce == Vec3{} && l.emitters == Vec3{});
            sky += l.sky.y;
        }
        const float limit = 2 * request.settings.grid.spacing;
        for (auto& d : p.distance)
            CHECK(close(d.mean, limit) && close(d.square, limit * limit));
    }
    CHECK(sky > 0);
    return 0;
}
int styles(Engine& app) {
    Scene scene;
    add(scene, -2, 5);
    add(scene, .5f, 4).material.emissive = {.5f, .35f, .25f};  // Behind the camera.
    auto draws                           = app.upload_scene(scene);
    CHECK(draws.size() == 2);
    ProbeUpdateCapture result;
    ProbeUpdate update{true, &result};
    ProbeRayRequest request{{{{-2, -2, -2.5f}, 1, {5, 5, 4}}, 156}, nullptr, &update};
    for (auto effect : {sandbox::pbr, sandbox::toon, sandbox::zine}) {
        sandbox::Style style;
        style.effect     = effect;
        auto lighting    = style.apply(dark());
        lighting.shadows = lighting.antialiasing = false;
        lighting.light_mode                      = LightMode::clustered;
        HdrImage off, live, replay;
        auto capture = [&](HdrImage& hdr) {
            return app.render({}, draws, {}, lighting, nullptr, {}, &hdr);
        };
        CHECK(capture(off));
        lighting.probe_rays  = &request;
        update.reset_history = true;
        CHECK(capture(live) && result.volume && !app.stats().probe_rays.history_submission);
        update.reset_history = false;
        CHECK(capture(live) && app.stats().probe_rays.feedback_enabled &&
              app.stats().probe_rays.history_submission == app.stats().submitted - 1);
        lighting.probe_rays = nullptr;
        lighting.probes     = result.volume;
        CHECK(capture(replay) && live.rgba == replay.rgba);
        const auto k = (live.height / 2 * live.width + live.width / 2) * 4;
        CHECK(live.rgba[k] > off.rgba[k] + .02f);
        for (size_t i = 0; i < live.rgba.size(); ++i) {
            CHECK(std::isfinite(live.rgba[i]));
            if (i % 4 == 3 || (effect == sandbox::zine && i % 4 != 0))
                CHECK(live.rgba[i] == off.rgba[i]);
        }
    }
    CHECK(app.release_assets());
    return 0;
}

// A closed box with uniform emission has a known solution when every hit sees
// at least one probe. Keep the rays fixed to isolate the recurrence from
// visibility changes at edges. Red uses an overbright tint, green
// converges in a few hundred frames, and blue absorbs all incident light.
int cavity(Engine& app) {
    Scene scene;
    constexpr Vec3 source{.2f, 1.25f, .75f}, tint{2, .5f, 0};
    auto wall = [&](Vec3 u, Vec3 v) {
        auto& item = add(scene, 0);
        const Vec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        item.world_matrix =
            Mat4{u.x, u.y, u.z, 0, v.x, v.y, v.z, 0, n.x, n.y, n.z, 0, -n.x, -n.y, -n.z, 1};
        item.material.tint     = tint;
        item.material.emissive = source;
    };
    const Vec3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    wall(x, y);
    wall(y, x);
    wall(y, z);
    wall(z, y);
    wall(x, z);
    wall(z, x);
    auto draws = app.upload_scene(scene);
    CHECK(draws.size() == 6);
    ProbeUpdateCapture output;
    ProbeUpdate update;
    ProbeRayRequest query{{{{-.625f, -.625f, -.625f}, 1.25f, {2, 2, 2}}, 156}, nullptr, &update};
    auto light    = dark();
    light.shadows = light.antialiasing = false;
    light.probe_rays                   = &query;
    constexpr unsigned stop = 256, tail = 128;
    double r = 0, g = 0, b = 0;
    float worst = 0;
    for (unsigned i = 0; i <= stop + tail; ++i) {
        // Total(n+1) = .97 Total(n) + .03 (emission + reflectance Total(n)).
        // Removing emission must still allow old energy to bounce and decay.
        const auto input = i < stop ? source : Vec3{};
        const Vec3 reflected{float(.96 * r), float(.48 * g), 0};
        r = i ? .97 * r + .03 * (input.x + .96 * r) : input.x;
        g = i ? .97 * g + .03 * (input.y + .48 * g) : input.y;
        b = i ? .97 * b + .03 * input.z : input.z;
        if (i == stop)
            for (auto& d : draws)
                d.material.emissive = {};
        const bool capture = i < 3 || i % 32 == 0 || i + 1 == stop;
        update.readback    = capture ? &output : nullptr;
        const auto prior   = app.stats().submitted;
        CHECK(app.render({}, draws, {}, light));
        const auto stats = app.stats().probe_rays;
        CHECK(stats.feedback_enabled && stats.history_submission == (i ? prior : 0) &&
              !stats.readback && stats.update_readback == capture);
        if (!capture) continue;
        CHECK(output.volume && output.rays.size() == 512);
        for (const auto& ray : output.rays) {
            CHECK(ray.distance >= 0 && close(ray.emission, input));
            worst = std::max(worst, error(ray.light, reflected));
        }
        const Vec3 total{float(r), float(g), float(b)};
        for (const auto& probe : output.volume->data())
            for (const auto& l : probe.light) {
                CHECK(l.sky == Vec3{} && l.bounce.z == 0 && l.total().x < 5.001f);
                worst = std::max(worst, error(l.total(), total));
            }
        const auto value = output.volume->data()[0].light[0].total();
        std::cout << "Cavity " << app.stats().frames_in_flight << " slots  update " << i + 1
                  << "  total " << value.x << " " << value.y << " " << value.z << "  max error "
                  << worst << "\n";
        CHECK(worst < .0001f);
    }
    // Reset with the light still off. No stale energy may appear.
    update.reset_history = true;
    CHECK(app.render({}, draws, {}, light) && !app.stats().probe_rays.history_submission);
    for (const auto& p : output.volume->data())
        for (const auto& l : p.light)
            CHECK(l.total() == Vec3{});
    // With rotation, a wall hit near an edge can lose all visible neighbors.
    // Replay the entire chain on the CPU using its own intersections, light,
    // moments and history. Only the directions come from the GPU.
    for (auto& d : draws)
        d.material.emissive = source;
    ProbeRayCapture paths;
    query.readback = &paths;
    const PathTracer reference(scene, 2);
    std::shared_ptr<const ProbeVolume> oracle;
    unsigned rejected = 0;
    float rayError    = 0;
    for (unsigned i = 0; i < 16; ++i) {
        query.settings.pass  = i;
        update.reset_history = i == 0;
        CHECK(app.render({}, draws, {}, light));
        const auto rays =
            reference.light_probe_rays(query.settings, light, paths.directions, {}, oracle.get());
        CHECK(rays.size() == output.rays.size() && output.volume);
        for (size_t j = 0; j < rays.size(); ++j) {
            CHECK(rays[j].distance >= 0 && output.rays[j].distance >= 0);
            if (i && rays[j].light == Vec3{}) ++rejected;
            rayError = std::max(rayError, error(output.rays[j].light, rays[j].light));
        }
        oracle = blend_probe_rays(query.settings, rays, paths.directions, oracle.get(), 2);
        CHECK(same(*oracle, *output.volume, .0001f));
    }
    std::cout << "Rotating cavity  rejected " << rejected << " of " << 15 * 512
              << "  max light error " << rayError << '\n';
    CHECK(rayError < .0001f && rejected < 15 * 512 / 100);
    CHECK(app.release_assets());
    return 0;
}

int single() {
    Engine app;
    RendererOptions opt;
    opt.probe_rays       = true;
    opt.frames_in_flight = 1;
    opt.indexed_textures = false;
    CHECK(app.open(164, 100, "Single-slot probe history", {}, nullptr, nullptr, opt));
    CHECK(app.stats().ray_queries);
    CHECK(cavity(app) == 0);
    return history(app);
}
int check(bool required, bool fallback) {
    Engine app;
    RendererOptions opt;
    opt.probe_rays = true;
    CHECK(app.open(172, 108, "Live probe lighting", sandbox::programs, nullptr, nullptr, opt));
    if (!app.stats().ray_queries) {
        ProbeUpdate update;
        ProbeRayRequest request{raySettings(), nullptr, &update};
        auto lighting       = dark();
        lighting.probe_rays = &request;
        CHECK(!required && !app.render({}, {}, {}, lighting) && !app.stats().submitted);
        lighting.probe_rays = nullptr;
        CHECK(app.render({}, {}, {}, lighting) && app.stats().submitted == 1);
        return fallback ? 0 : 77;
    }
    CHECK(!fallback);
    CHECK(parity(app) == 0);
    CHECK(grazing(app) == 0);
    CHECK(blockers(app) == 0);
    CHECK(posed(app) == 0);
    CHECK(styles(app) == 0);
    CHECK(cavity(app) == 0);
    CHECK(history(app) == 0);
    return 0;
}
}  // namespace
int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    const int status            = check(mode == "--require-rays", mode == "--expect-fallback");
    if (status || mode == "--expect-fallback") return status;
    return single();
}
