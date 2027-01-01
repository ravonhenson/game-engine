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
// Scratch comes from the same queue's preceding submission, even when two
// slots alternate. Protect its last compute readers before the next overwrite.
bool scratchBarrier(const Engine& app, std::string_view stream, std::string_view writer) {
    using namespace engine::graph;
    const auto plan     = app.inspect_graph().plan;
    const auto resource = std::ranges::find(plan.resources, stream, &Resource::name);
    if (resource == plan.resources.end() || resource->initial != Access::computeWrite) return false;
    const auto id = static_cast<ResourceId>(resource - plan.resources.begin());
    for (const auto& step : plan.steps) {
        for (auto use : step.uses) {
            if (use.resource != id) continue;
            return step.name == writer && use.access == Access::computeWrite &&
                   std::ranges::any_of(step.barriers, [&](auto barrier) {
                       return barrier.resource == id && barrier.before == Access::computeWrite &&
                              barrier.after == Access::computeWrite;
                   });
        }
    }
    return false;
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
        if (x.placement != y.placement || !close(x.samples.light, y.samples.light) ||
            !close(x.samples.distance, y.samples.distance) ||
            !close(x.samples.sources, y.samples.sources) ||
            x.samples.recovery != y.samples.recovery)
            return false;
        for (size_t k = 0; k < x.light.size(); ++k) {
            const auto& p = x.light[k];
            const auto& q = y.light[k];
            light         = std::max({light, error(p.sky, q.sky), error(p.bounce, q.bounce),
                                      error(p.emitters, q.emitters),
                                      std::abs(p.sky_occlusion - q.sky_occlusion)});
        }
        // In a hierarchy the range doubles per level and the second
        // moment grows by four. Compare in cells and squared cells, so
        // fine and coarse levels have the same precision requirement.
        const float unit = a.grid().scrolling() ? a.grid().spacing_at(uint32_t(i)) : 1.f;
        for (size_t k = 0; k < x.distance.size(); ++k) {
            const auto p = x.distance[k], q = y.distance[k];
            moment = std::max({moment, std::abs(p.mean - q.mean) / unit,
                               std::abs(p.square - q.square) / (unit * unit)});
        }
    }
    std::cout << "Max texel errors  light " << light
              << (a.grid().scrolling() ? "  cell moments " : "  moments ") << moment << '\n';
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
    PointLight primary{{0, 1, .5f}, {.4f, .8f, 1.2f}, 6};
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
        auto expected =
            reference.light_probe_rays(request.settings, lighting, paths.directions, primary,
                                       previous, paths.placements, result.changes);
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
        auto replay = blend_probe_rays(request.settings, result.rays, paths.directions, previous, 3,
                                       paths.placements, result.changes);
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
    CHECK(result.changes.adaptive && result.changes.global().light == 0 &&
          result.changes.global().distance == ProbeHistoryLength::limit);
    CHECK(app.stats().probe_rays.history_submission == first.submitted && validHistoryReads(app));
    ++request.settings.pass;
    request.settings.mask = 2;
    CHECK(run() && !app.stats().probe_rays.history_submission && verify(nullptr));
    // Match spherical emitter directions and shadow endpoints on both
    // implementations. Maps affect camera shading only, never these rays.
    request.settings.mask = 0xff;
    ++request.settings.pass;
    lighting.points                  = points;
    primary.source_radius            = .065f;
    points[0].source_radius          = .14f;
    points[1].cast_shadows           = false;
    spots[0].source_radius           = .22f;
    lighting.local_shadows.filter    = LocalShadowFilter::soft;
    lighting.local_shadows.tile_size = 128;
    CHECK(run() && verify(nullptr));
    CHECK(app.stats().local_shadows.updated == 3);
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
    auto cpu = PathTracer(scene, 2).light_probe_rays(query.settings, lighting, paths.directions, {},
                                                     nullptr, paths.placements);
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
    // Terrain packs climate data into these attributes. Ignore them on
    // both tracing paths when the draw requests geometric normals.
    draws[0].ray_face_normal = scene.draws[0].ray_face_normal = true;
    CHECK(app.render({}, draws, {}, lighting));
    auto flat = PathTracer(scene, 2).light_probe_rays(query.settings, lighting, paths.directions,
                                                      {}, nullptr, paths.placements);
    CHECK(flat.size() == cpu.size());
    size_t changed = 0;
    for (size_t i = 0; i < flat.size(); ++i) {
        CHECK(close(flat[i].light, out.rays[i].light, .00002f));
        changed += error(flat[i].light, cpu[i].light) > .1f;
    }
    CHECK(changed > 20);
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
        const auto expected = PathTracer(scene, 2).light_probe_rays(
            request.settings, lighting, hits.directions, {}, nullptr, hits.placements);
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
    auto snapshot          = [&] {
        auto frozen = scene;
        frozen.draws.clear();
        for (const auto& actor : actors) {
            auto d         = body;
            d.world_matrix = affine::compose(model_matrix(actor.position, {1, 1, 1}, actor.yaw),
                                                      poses[actor.pose]);
            frozen.draws.push_back(d);
        }
        return PathTracer(std::move(frozen), 2);
    };
    for (int frame = 0; frame < 4; ++frame) {
        if (frame == 2) {
            poses[1] = model_matrix({}, {1, 1, 1}, .53f);
            if (app.stats().gpu_geometry) lighting.geometry = GeometryMode::gpu;
        }
        const auto previous = output.volume;
        CHECK(app.render({}, {}, {}, lighting, nullptr, population));
        auto reference = snapshot().light_probe_rays(request.settings, lighting, paths.directions,
                                                     {}, previous.get(), paths.placements);
        unsigned lit   = 0;
        CHECK(reference.size() == output.rays.size());
        for (size_t i = 0; i < reference.size(); ++i) {
            CHECK(close(reference[i].light, output.rays[i].light, .00002f));
            lit += reference[i].light.x > 0;
        }
        CHECK(lit > 200 && app.stats().probe_rays.posed_meshes == 2);
        CHECK(bool(app.stats().probe_rays.change_regions) == (frame == 2));
        CHECK(app.stats().probe_rays.skinned_vertices == (frame < 2 ? 8u : 4u));
        ++request.settings.pass;
    }
    // Put one nominal center on the moving joint. Its relocation must
    // follow the deformed triangle even when the actor transform is fixed.
    request.settings.grid.origin = actors[1].position;
    ProbePlacement previous;
    for (float angle : {0.f, .45f, -.45f}) {
        poses[1] = model_matrix({}, {1, 1, 1}, angle);
        CHECK(app.render({}, {}, {}, lighting, nullptr, population));
        const auto cells = snapshot().place_probes(request.settings);
        CHECK(cells == paths.placements);
        CHECK(cells[0].state == ProbeState::relocated && cells[0] != previous);
        previous = cells[0];
        ++request.settings.pass;
    }
    CHECK(app.release_assets());
    return 0;
}

int weightedJoints(Engine& app) {
    Scene scene;
    add(scene, 0);
    // Vertex 1 belongs to one triangle of two equal-area triangles.
    // Its joint accounts for 1/6 of the mesh. Joint 2 has no influence.
    scene.meshes[0].vertices[1].joints[0] = 1;
    const auto draws                      = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    const std::array models{InstanceModel{draws[0], draws[0], 0, 2, 10}};
    const std::array actors{Instance{{0, 0, -1}, 0, 0, 0, 1, {30}}};
    const auto identity = model_matrix({}, {1, 1, 1}, 0);
    std::array poses{identity, identity, identity};
    const InstanceScene population{models, actors, poses, 3};
    ProbeUpdateCapture out;
    ProbeUpdate update{true, &out};
    update.classify = false;
    ProbeRayRequest request{{ProbeGrid::around({}, 1, {4, 4, 4}, 2), 156}, nullptr, &update};
    auto light       = dark();
    light.probe_rays = &request;
    auto step        = [&] {
        ++request.settings.pass;
        if (!app.render({}, {}, {}, light, nullptr, population)) return false;
        update.reset_history = false;
        return true;
    };
    CHECK(step());
    poses[2][12] = 30.f;
    CHECK(step() && out.changes.regions().empty());
    poses[1][12] = .06f;
    CHECK(step() && out.changes.regions().size() == 2);
    for (const auto& box : out.changes.regions()) {
        CHECK(close(box.geometry, .06f / std::sqrt(6.f)));
        CHECK(box.high.x < 1.1f);
    }
    CHECK(app.release_assets());
    return 0;
}

int placement(Engine& app, bool profiled) {
    auto scene           = placementScene();
    auto extra           = scene.draws[1];
    extra.scale.x        = .0001f;
    extra.position.x     = -.0257f;
    extra.material.alpha = {AlphaMode::mask, 0, .5f};
    scene.draws.push_back(extra);
    auto draws = app.upload_scene(scene);
    CHECK(draws.size() == 4);
    ProbeRayCapture paths;
    ProbeUpdateCapture result;
    ProbeUpdate update{false, &result};
    update.adaptive = false;  // Isolate placement changes with the step 5 control.
    ProbeRayRequest request{placementGrid(), &paths, &update};
    auto light    = dark();
    light.shadows = light.antialiasing = false;
    light.probe_rays                   = &request;
    const auto run                     = [&] { return app.render({}, draws, {}, light); };
    // Move the exit, clear the cell, encase it, bring it back to life,
    // then add and remove a second thin wall across its escape path.
    struct Step {
        float x, width;
        ProbeState state;
    };
    using enum ProbeState;
    constexpr Step steps[] = {{.025f, -.05f, relocated},  {.025f, -.05f, relocated},
                              {.0505f, -.05f, relocated}, {.4f, -.05f, valid},
                              {0, -.6f, inactive},        {.025f, -.05f, relocated},
                              {.025f, -.05f, inactive},   {.025f, -.05f, relocated}};
    for (unsigned frame = 0; frame < std::size(steps); ++frame) {
        const auto step     = steps[frame];
        draws[1].position.x = scene.draws[1].position.x = step.x;
        draws[1].scale.x = scene.draws[1].scale.x = step.width;
        const Alpha alpha                         = frame == 6   ? Alpha{}
                                                    : frame == 7 ? Alpha{AlphaMode::blend, .4f, .5f}
                                                                 : Alpha{AlphaMode::mask, 0, .5f};
        draws[3].material.alpha = scene.draws[3].material.alpha = alpha;
        request.settings.pass                                   = frame;
        const auto prior                                        = result.volume;
        const auto prev                                         = app.stats().submitted;
        CHECK(run() && result.volume);
        const auto submitted = app.stats();
        const auto& stats    = submitted.probe_rays;
        // The profiled fixture uses one slot. A completed count belongs
        // to the last accepted pose, even if this pose changed the totals.
        const auto delayed = submitted.frame.previous_probe_states;
        if (profiled && prior) {
            CHECK(submitted.frame.completed_submission == prev && delayed);
            CHECK(ProbeCounts{delayed->valid, delayed->relocated, delayed->inactive} ==
                  prior->counts());
        } else
            CHECK(!delayed);
        CHECK(stats.classified && stats.placement_bytes == 16 + 20 * sizeof(ProbePlacement));
        CHECK(stats.history_submission == (frame ? prev : 0) && validHistoryReads(app));
        CHECK(pass(app, "Classify probes") && pass(app, "Read probe counts") == profiled);
        PathTracer oracle(scene, 2);
        auto cells = oracle.place_probes(request.settings);
        CHECK(cells.size() == 20 && cells == paths.placements && cells[2].state == step.state);
        if (!frame) CHECK(result.volume->counts() == ProbeCounts{8, 8, 4});
        if (frame == 2) CHECK(prior->data()[2].placement != cells[2]);
        const auto expected = oracle.light_probe_rays(request.settings, light, paths.directions, {},
                                                      prior.get(), cells);
        CHECK(expected.size() == result.rays.size() && expected.size() == 20 * 64);
        for (size_t i = 0; i < expected.size(); ++i) {
            const auto& r = result.rays[i];
            CHECK(close(r.distance, expected[i].distance, .00005f));
            CHECK(close(r.light, expected[i].light, .00005f));
            CHECK(close(r.emission, expected[i].emission, .00001f));
            if (cells[i / 64].state == inactive) CHECK(r.light == Vec3{} && r.emission == Vec3{});
        }
        auto replay = blend_probe_rays(request.settings, result.rays, paths.directions, prior.get(),
                                       2, cells);
        CHECK(same(*replay, *result.volume, .00005f));
        if (frame < 2) {
            CHECK(wallTransfer(*result.volume) == 0);
            continue;
        }
        // Check local invalidation independently from the history replay.
        auto cold =
            blend_probe_rays(request.settings, result.rays, paths.directions, nullptr, 1, cells);
        for (const auto& m : result.volume->data()[0].distance)
            CHECK(!m.mean && !m.square);
        for (size_t k = 0; k < Probe::light_side * Probe::light_side; ++k) {
            const auto& a = result.volume->data()[2].light[k];
            const auto& b = cold->data()[2].light[k];
            CHECK(close(a.total(), b.total()));
            CHECK(close(result.volume->data()[1].light[k].total(),
                        prior->data()[1].light[k].total() * .97f +
                            cold->data()[1].light[k].total() * .03f));
        }
        for (size_t k = 0; k < Probe::distance_side * Probe::distance_side; ++k) {
            const auto& a = result.volume->data()[2].distance[k];
            const auto& b = cold->data()[2].distance[k];
            CHECK(close(a.mean, b.mean) && close(a.square, b.square));
        }
    }
    update.classify = false;
    CHECK(run() && paths.placements.empty() && !pass(app, "Classify probes"));
    CHECK(!app.stats().probe_rays.placement_bytes && !app.stats().probe_rays.history_submission);
    CHECK(result.volume->counts() == ProbeCounts{20, 0, 0});
    request.readback = nullptr;
    update.readback  = nullptr;
    update.classify  = true;
    CHECK(run() && !app.stats().probe_rays.history_submission && !pass(app, "Read probe lighting"));
    CHECK(!app.stats().frame.previous_probe_states);  // The regular grid had no counters.
    CHECK(run() && app.stats().probe_rays.history_submission && !pass(app, "Read probe hits"));
    CHECK(app.release_assets());
    if (profiled) {
        std::vector<profile::Frame> completed;
        CHECK(app.drain_profiles(completed) && !completed.empty());
        for (const auto& f : completed) {
            auto counts = f.previous_probe_states;
            CHECK(counts && counts->valid == 8 && counts->relocated == 8 && counts->inactive == 4);
        }
    }
    scene = overlappingSolids();
    draws = app.upload_scene(scene);
    CHECK(draws.size() == 3);
    request.readback      = &paths;
    request.settings.mask = 6;
    CHECK(run() && paths.placements.size() == 20 && paths.placements[2].state == relocated);
    request.settings.mask = 7;
    CHECK(run() && paths.placements.size() == 20 && paths.placements[2].state == inactive);
    CHECK(app.release_assets());
    return 0;
}

// Compare actual intersections, illumination and feedback after a whole-world
// translation. Fractional spacings are exactly representable at both locations.
int translated(Engine& app) {
    Scene scene;
    auto& plane             = add(scene, -.875f, 64);
    plane.object_id         = {404};
    plane.material.emissive = {.4f, .2f, .1f};
    auto draws              = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    auto light    = dark();
    light.shadows = light.antialiasing = false;
    ProbeRayCapture paths;
    ProbeUpdateCapture capture;
    ProbeUpdate update{false, &capture};
    ProbeRayRequest request{raySettings(), &paths, &update};
    light.probe_rays = &request;
    std::array<std::shared_ptr<const ProbeVolume>, 3> source;
    for (const auto translation : {Vec3{}, Vec3{262144, -131072, 524288}}) {
        draws[0].position = plane.position + translation;
        for (unsigned i = 0; i < source.size(); ++i) {
            auto& cfg = request.settings;
            cfg.pass  = i;
            cfg.grid  = ProbeGrid::around(translation + Vec3{.25f * i, 0, 0}, .25f, {4, 4, 4}, 3);
            CHECK(app.render(Camera{translation}, draws, {}, light));
            const auto stats = app.stats().probe_rays;
            CHECK(stats.exposed == (i == 0 ? 192u : i == 1 ? 16u : 32u));
            CHECK(capture.volume->counts().valid == 192);
            if (translation == Vec3{}) {
                source[i] = capture.volume;
                continue;
            }
            // Rebase to the local grid for the texel-by-texel comparison.
            const auto cells = capture.volume->data();
            const ProbeVolume local(source[i]->grid(),
                                    std::vector<Probe>(cells.begin(), cells.end()));
            CHECK(same(local, *source[i], .0001f));
        }
    }
    // The plane is perpendicular to Z. Use actual ray distances to check
    // the sub-cell error without adding small values back to a large Z.
    update.classify = false;
    constexpr Vec3 base{0, 0, 524288};
    draws[0].position = plane.position + base;
    for (unsigned k = 0; k < 3; ++k) {
        const auto focus    = base + Vec3{0, 0, .125f * k};
        auto& cfg           = request.settings;
        cfg.grid            = ProbeGrid::around(focus, .1f, {6, 4, 5}, 3);
        cfg.pass            = k;
        const auto previous = k ? capture.volume : nullptr;
        CHECK(app.render(Camera{focus}, draws, {}, light));
        unsigned checked = 0;
        for (size_t i = 0; i < paths.directions.size(); ++i) {
            const float dz  = paths.directions[i].z;
            const float gap = draws[0].position.z - cfg.grid.center(uint32_t(i / 64)).z;
            if (std::abs(dz) < .5f || gap * dz <= 0) continue;
            CHECK(paths.hits[i].hit() && close(paths.hits[i].distance * dz, gap, .00002f));
            ++checked;
        }
        CHECK(checked > cfg.grid.size() * 10);
        const auto replay = blend_probe_rays(cfg, capture.rays, paths.directions, previous.get(), 2,
                                             paths.placements, capture.changes);
        CHECK(same(*replay, *capture.volume, .0001f));
    }
    CHECK(app.release_assets());
    return 0;
}

int fastChanges(Engine& app) {
    Scene scene;
    auto& panel             = add(scene, -.33f, .25f);
    panel.object_id         = {713};
    panel.position.x        = -1.75f;
    panel.material.emissive = {1, .1f, .05f};
    auto draws              = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    auto light    = dark();
    light.shadows = light.antialiasing = false;
    ProbeUpdateCapture capture;
    ProbeUpdate update{false, &capture};
    update.classify = false;
    ProbeRayRequest request{{{{-2.5f, -.25f, -.25f}, .25f, {21, 3, 3}}, 156}, nullptr, &update};
    light.probe_rays = &request;
    PointLight primary{};
    bool resident = true;
    auto run      = [&] {
        return app.render({}, std::span<const Draw>(draws).first(resident ? 1 : 0), primary, light);
    };
    auto at   = [&](unsigned x) -> const Probe& { return capture.volume->data()[21 * 4 + x]; };
    auto peak = [](const Probe& p) {
        float v = 0;
        for (const auto& l : p.light)
            v = std::max(v, l.total().x);
        return v;
    };
    CHECK(run() && peak(at(3)) > .1f && app.stats().probe_rays.tracking_bytes);
    draws[0].material.emissive = {};
    CHECK(run() && !peak(at(3)) && at(3).samples.light == 1);
    CHECK(at(3).samples.distance == ProbeHistoryLength::limit &&
          at(17).samples.light == ProbeHistoryLength::limit);
    CHECK(app.stats().probe_rays.change_regions == 1 && !app.stats().probe_rays.global_change);
    CHECK(run() && !app.stats().probe_rays.change_regions && at(3).samples.light == 2);
    draws[0].material.emissive = panel.material.emissive;
    CHECK(run() && peak(at(3)) > .1f && at(3).samples.sources == 1 && at(3).samples.light == 2);
    // Cell 7 lies in the extra diagonal of influence, beyond two
    // spacings. The panel can still supply a first-hit source here.
    CHECK(at(7).samples.light == 2 && at(7).samples.sources == 1 &&
          at(7).samples.distance == ProbeHistoryLength::limit &&
          at(10).samples.sources == ProbeHistoryLength::limit);
    draws[0].material.emissive = panel.material.emissive * .95f;
    CHECK(run() && at(3).samples.light == 2 && at(3).samples.sources == 1);
    draws[0].position.x += .03f;
    draws[0].material.emissive = panel.material.emissive * .92f;
    // The 3/95 fade and .03 movement independently limit the window.
    CHECK(run() && close(at(3).samples.light, .08f * .95f / .03f, .0001f) &&
          close(at(3).samples.distance, .25f * .25f / .03f, .0001f));
    draws[0].position.x = 1.75f;
    CHECK(run() && !peak(at(3)) && peak(at(17)) > .1f &&
          app.stats().probe_rays.change_regions == 2);
    CHECK(at(3).samples.distance == 1 && at(17).samples.distance == 1 &&
          at(10).samples.distance == ProbeHistoryLength::limit);
    resident = false;
    CHECK(run() && !peak(at(17)) && at(17).samples.distance == 1);
    resident = true;
    CHECK(run() && peak(at(17)) > .1f && at(17).samples.distance == 1);
    std::array points{PointLight{{-1.75f, 0, 0}, white, .5f, {71}, .1f},
                      PointLight{{0, 0, 0}, white, .25f, {72}, .1f}};
    light.points = points;
    CHECK(run() && at(3).samples.light == 1);
    std::swap(points[0], points[1]);
    light.exposure = 2;
    CHECK(run() && !app.stats().probe_rays.change_regions);
    points[1].range += .01f;
    points[1].position.x += .1f;
    CHECK(run() && at(3).samples.light == 3 && app.stats().probe_rays.change_regions == 2);
    SpotLight cone{{1.5f, 0, 0}, white, .3f};
    light.spots = {&cone, 1};
    CHECK(run() && at(17).samples.light == 1 && at(3).samples.light == 3.5f);
    primary = {{}, white};
    CHECK(run() && app.stats().probe_rays.global_change && at(3).samples.light == 1 &&
          at(17).samples.light == 1);
    CHECK(run() && !app.stats().probe_rays.global_change);
    ProbeChange region{{2, 0, 0}, {-2, 0, 0}};
    update.changes       = {&region, 1};
    const auto submitted = app.stats().submitted;
    CHECK(!run() && app.stats().submitted == submitted);
    region = {{0, 0, 0}, {0, 0, 0}};
    CHECK(run() && at(10).samples.distance == 1 && at(10).samples.light == 1 &&
          at(17).samples.light == 2.5f);
    update.changes  = {};
    update.adaptive = false;
    CHECK(run() && !app.stats().probe_rays.history_submission &&
          !app.stats().probe_rays.tracking_bytes);
    update.adaptive = true;
    CHECK(run() && !app.stats().probe_rays.history_submission);
    // Shadow visibility affects probe illumination independently of the
    // shadow-map fit. With the sun off, the toggle has no effect at all.
    light.shadows = true;
    CHECK(run() && !app.stats().probe_rays.global_change);
    light.sun_radiance = white;
    CHECK(run() && app.stats().probe_rays.global_change && at(17).samples.light == 1);
    light.sun_direction = light.sun_direction * 2;
    light.shadow_extent *= 2;
    CHECK(run() && !app.stats().probe_rays.global_change && at(17).samples.light == 2);
    light.shadows = false;
    CHECK(run() && app.stats().probe_rays.global_change && at(17).samples.light == 1);
    CHECK(at(17).samples.distance == ProbeHistoryLength::limit);
    draws[0].cast_shadows = !draws[0].cast_shadows;
    CHECK(run() && !app.stats().probe_rays.global_change && at(17).samples.light == 1);
    CHECK(at(17).samples.distance == ProbeHistoryLength::limit && at(3).samples.light == 2);
    draws[0].material.emission = 1;
    CHECK(run() && at(17).samples.light == 2);
    draws[0].material.tint = {};
    CHECK(run() && at(17).samples.light == 1);
    CHECK(app.release_assets());
    return 0;
}

int continuousMotion(Engine& app) {
    Scene scene;
    add(scene, -1, 2).object_id = {100};
    auto draws                  = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    auto light         = dark();
    light.sun_radiance = white;
    light.environment  = 1;  // First-hit sky remains independent of sun and lamp edits.
    light.shadows = light.antialiasing = false;
    ProbeRayCapture rays;
    ProbeUpdateCapture output;
    ProbeUpdate update{true, &output};
    // Isolate history from genuine placement transitions.
    update.classify = false;
    ProbeRayRequest request{{ProbeGrid::around({}, 1, {4, 4, 4}, 4), 156}, &rays, &update};
    light.probe_rays = &request;
    PointLight point{{0, 0, 0}, white};
    auto run = [&] {
        ++request.settings.pass;
        if (!app.render({}, draws, point, light)) return false;
        update.reset_history = false;
        return true;
    };
    constexpr float full = ProbeHistoryLength::limit;
    // 24 minutes at 60 Hz. Change all three inputs on every submission.
    for (unsigned frame = 0; frame < 72; ++frame) {
        const float t       = frame * (2 * pi / (24 * 60 * 60));
        light.sun_direction = {std::sin(t), 0, std::cos(t)};
        point.position.x    = frame * .001f;
        draws[0].position.x = frame * .0005f;
        CHECK(run() && !app.stats().probe_rays.global_change &&
              !app.stats().probe_rays.change_regions);
        const float age = std::min(float(frame + 1), full);
        for (const auto& probe : output.volume->data())
            CHECK(probe.samples.light == age && probe.samples.distance == age &&
                  probe.samples.sources == age && !probe.samples.recovery);
    }
    const auto per = request.settings.grid.cells_per_level();
    auto age       = [&](unsigned level) { return output.volume->data()[level * per].samples; };
    // The coarse grids keep accumulating. A global lamp has no bearing
    // on the sky or geometry. Compare the fractional GPU weights to CPU.
    for (unsigned i = 0; i < 40; ++i) {
        const auto prior = output.volume;
        point.position.x += .03125f;
        CHECK(run() && app.stats().probe_rays.global_change);
        CHECK(close(age(0).light, 16, .0001f) && close(age(1).light, 32, .0001f));
        CHECK(age(2).light == full && age(3).light == full && age(0).distance == full &&
              age(0).sources == full && !age(2).recovery);
        if (i == 39) {
            const auto cpu = blend_probe_rays(request.settings, output.rays, rays.directions,
                                              prior.get(), 2, {}, output.changes);
            CHECK(same(*cpu, *output.volume, .0001f));
        }
    }
    auto prior = output.volume;
    draws[0].position.x += .04f;
    CHECK(run() && app.stats().probe_rays.change_regions == 2);
    const auto cpu = blend_probe_rays(request.settings, output.rays, rays.directions, prior.get(),
                                      2, {}, output.changes);
    CHECK(same(*cpu, *output.volume, .0001f));
    CHECK(close(age(0).light, 12.5f, .001f) && close(age(0).distance, 6.25f, .001f) &&
          age(3).light == full && age(3).distance == full);
    light.sun_radiance = white * .995f;
    CHECK(run() && close(age(3).light, 16, .001f) && age(3).sources == full);
    light.sun_direction = {.008f, 0, 1};
    CHECK(run() && age(3).light > 3 && age(3).light < 10 && age(3).sources == full);
    prior              = output.volume;
    light.sun_radiance = {};
    CHECK(run() && age(3).light == 1 && age(3).sources == full);
    CHECK(same(*blend_probe_rays(request.settings, output.rays, rays.directions, prior.get(), 2, {},
                                 output.changes),
               *output.volume, .0001f));
    // Brightness also moves every frame at sunrise. A tiny positive
    // first sample against existing daylight must not reset all cells.
    for (unsigned i = 1; i <= 48; ++i) {
        const float t       = i * (2 * pi / (24 * 60 * 60));
        light.sun_direction = {std::cos(t), std::sin(t), 0};
        light.sun_radiance  = white * (3.8f * std::sin(t));
        CHECK(run() && !app.stats().probe_rays.global_change);
    }
    CHECK(age(0).light == full && age(3).light == full && age(3).sources == full);
    prior       = output.volume;
    point.range = 2;
    CHECK(run() && age(3).light == 1 && age(3).sources == full);
    CHECK(same(*blend_probe_rays(request.settings, output.rays, rays.directions, prior.get(), 2, {},
                                 output.changes),
               *output.volume, .0001f));
    CHECK(app.release_assets());
    return 0;
}

int scrolling(Engine& app) {
    Scene scene;
    auto& plane             = add(scene, -.4375f, 6);
    plane.material.emissive = {.1f, .03f, .05f};
    plane.object_id         = {101};
    auto& reflector         = add(scene, .4375f, 6);
    reflector.material.tint = {.36f, .38f, .33f};
    reflector.object_id     = {102};
    auto draws              = app.upload_scene(scene);
    CHECK(draws.size() == 2);
    ProbeRayCapture rays;
    ProbeUpdateCapture result;
    ProbeUpdate update{false, &result};
    ProbeRayRequest request{raySettings(), &rays, &update};
    auto light         = dark();
    light.shadows      = false;
    light.probe_rays   = &request;
    light.antialiasing = light.temporal_aa = true;
    const PathTracer oracle(scene, 2);
    struct Step {
        Vec3 focus;
        float step;
        bool cut{};
    };
    constexpr Step steps[] = {{{}, .25f},
                              {{.21f, 0, 0}, .25f},
                              {{.26f, 0, 0}, .25f},
                              {{-.01f, .3f, -.24f}, .25f},
                              {{-.01f, .3f, -.24f}, .5f},
                              {{-.01f, .3f, -.24f}, .25f, true},
                              {{524288, -524288, 131072}, .25f, true},
                              {{524288.25f, -524288.25f, 131072}, .25f},
                              {{}, .25f},
                              {{.5f, 0, 0}, .25f}};
    for (unsigned frame = 0; frame < std::size(steps); ++frame) {
        const auto [focus, spacing, cut] = steps[frame];
        if (cut) app.reset_history();
        auto& cfg         = request.settings;
        const auto levels = spacing == .5f ? 2u : 3u;
        cfg.grid          = ProbeGrid::around(focus, spacing, {5, 4, 4}, levels);
        cfg.pass          = frame;
        const auto prior  = result.volume;
        const auto overlap =
            prior ? ProbeOverlap::between(cfg.grid, prior->grid()) : ProbeOverlap{};
        const auto last = app.stats().submitted;
        const auto prev = overlap.retained ? prior.get() : nullptr;
        CHECK(app.render(Camera{focus}, draws, {}, light));
        const auto stats = app.stats().probe_rays;
        CHECK(stats.levels == levels && stats.probes == levels * 80 &&
              stats.retained == overlap.retained && stats.exposed == stats.probes - stats.retained);
        CHECK(stats.adaptive && !stats.global_change && !stats.change_regions);
        CHECK(stats.history_submission == (prev ? last : 0) &&
              app.inspect_graph().previous_temporal == (prev && !cut ? last : 0));
        CHECK(validHistoryReads(app));
        CHECK(result.volume && rays.placements == oracle.place_probes(cfg));
        const auto lit = oracle.light_probe_rays(cfg, light, rays.directions, {}, prev,
                                                 rays.placements, result.changes);
        CHECK(lit.size() == result.rays.size() && lit.size() == stats.probes * 64);
        for (size_t i = 0; i < lit.size(); ++i) {
            CHECK(close(lit[i].light, result.rays[i].light, .0002f));
            CHECK(close(lit[i].emission, result.rays[i].emission, .00001f));
        }
        const auto replay = blend_probe_rays(cfg, result.rays, rays.directions, prev, 2,
                                             rays.placements, result.changes);
        CHECK(same(*replay, *result.volume, .00008f));
        for (uint32_t i = 0; i < stats.probes; ++i) {
            const auto j        = overlap.previous_index(cfg.grid, i);
            const auto expected = j == UINT32_MAX ? 1.f : prior->data()[j].samples.light + 1;
            CHECK(close(result.volume->data()[i].samples.light, expected));
        }
    }
    // Cross a cell while adding and removing levels. A simultaneous edit
    // must affect only the matching world cells after remapping.
    const ProbeChange repaint{{-.375f, 0, 0}, {-.375f, 0, 0}, ProbeChange::Kind::shading};
    const unsigned levels[] = {1, 1, ProbeGrid::max_levels, ProbeGrid::max_levels, 1};
    for (unsigned k = 0; k < std::size(levels); ++k) {
        auto& cfg = request.settings;
        const Vec3 focus{k == 3 ? .25f : 0.f, 0, 0};
        cfg.grid = ProbeGrid::around(focus, .25f, {5, 4, 4}, levels[k]);
        ++cfg.pass;
        update.reset_history = k == 0;
        update.changes       = {&repaint, k == 3 ? 1u : 0u};
        const auto prior     = k ? result.volume : nullptr;
        CHECK(app.render(Camera{focus}, draws, {}, light));
        const auto stats = app.stats().probe_rays;
        CHECK(stats.levels == levels[k] && stats.change_regions == (k == 3 ? 1u : 0u));
        CHECK(stats.retained == (k == 0 ? 0u : k == 3 ? 464u : k == 4 ? 64u : 80u));
        const auto replay = blend_probe_rays(cfg, result.rays, rays.directions, prior.get(), 2,
                                             rays.placements, result.changes);
        CHECK(same(*replay, *result.volume, .0001f));
        if (k == 3) {
            const auto cells = result.volume->data();
            CHECK(cells[0].samples.light == 2 && cells[0].samples.sources == 1 &&
                  cells[0].samples.distance == 4);
            CHECK(cells[2].samples.light == 4 && cells[2].samples.sources == 4);
            CHECK(cells[4].samples.light == 1 && cells[4].samples.distance == 1);
        }
    }
    // Reserve a larger future footprint on both volume buffers and every
    // slot. History, active byte counts and work must still follow the grid.
    request.readback      = nullptr;
    update                = {};
    update.reserve_probes = 5 * 8 * 8 * 8;
    request.settings.grid = ProbeGrid::around({}, .25f, {8, 8, 8}, 4);
    for (unsigned frame = 0; frame < 4; ++frame) {
        ++request.settings.pass;
        CHECK(app.render({}, draws, {}, light));
    }
    const auto budget     = app.stats().device_memory.bytes;
    const auto last       = app.stats().submitted;
    update.reserve_probes = UINT32_MAX;
    CHECK(!app.render({}, draws, {}, light) && app.stats().submitted == last);
    update.reserve_probes = 0;
    for (unsigned frame = 0; frame < 8; ++frame) {
        const bool zoom  = (frame / 2) % 2 == 0;
        const auto count = (zoom ? 5u : 4u) * 8 * 8 * 8;
        request.settings.grid =
            ProbeGrid::around({}, zoom ? .125f : .25f, {8, 8, 8}, zoom ? 5u : 4u);
        ++request.settings.pass;
        CHECK(app.render({}, draws, {}, light));
        const auto s  = app.stats();
        const auto& q = s.probe_rays;
        CHECK(s.device_memory.bytes == budget && q.probes == count &&
              q.history_submission == last + frame);
        CHECK(q.hit_bytes == count * 64 * sizeof(ProbeRayHit) &&
              q.volume_bytes == count * sizeof(Probe));
        CHECK(q.radiance_bytes == count * 64 * sizeof(ProbeRadiance) &&
              q.direction_bytes == count * 64 * sizeof(Vec3));
        CHECK(!q.built_meshes && !q.built_top && !q.readback && !q.update_readback);
    }
    request.readback      = &rays;
    request.settings.grid = ProbeGrid::around({}, .25f, {5, 4, 4}, 3);
    // A raw ray request must still use the right per-level center without
    // requiring the live lighting or raster volume bindings.
    request.update = nullptr;
    CHECK(app.render({}, draws, {}, light) && rays.placements.empty());
    const auto hits = oracle.trace_probe_rays(request.settings, rays.directions);
    CHECK(hits.size() == rays.hits.size());
    for (size_t i = 0; i < hits.size(); ++i)
        CHECK(hits[i].hit() == rays.hits[i].hit() &&
              close(hits[i].distance, rays.hits[i].distance, .0001f));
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
    update.adaptive = false;  // Fixed decay control.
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
        CHECK(scratchBarrier(app, "Probe hits", "Trace probe rays"));
        CHECK(scratchBarrier(app, "Probe radiance", "Light probe hits"));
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
    update.classify = false;
    CHECK(run() && !app.stats().probe_rays.history_submission &&
          !app.stats().probe_rays.classified && !app.inspect_graph().previous_temporal);
    CHECK(run() && app.stats().probe_rays.history_submission &&
          app.inspect_graph().previous_temporal);
    update.classify = true;
    CHECK(run() && !app.stats().probe_rays.history_submission &&
          app.stats().probe_rays.classified && !app.inspect_graph().previous_temporal);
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
    for (const auto grid :
         {request.settings.grid, ProbeGrid::around({0, 0, -2}, .25f, {6, 6, 6}, 3)}) {
        request.settings.grid = grid;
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
    update.adaptive = false;  // Analytic 97% feedback recurrence.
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
        CHECK(output.volume && output.rays.size() == 512 &&
              output.volume->counts() == ProbeCounts{8, 0, 0});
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
    CHECK(app.enable_profiling(profile::Detail::graph));
    CHECK(placement(app, true) == 0);
    CHECK(translated(app) == 0);
    CHECK(fastChanges(app) == 0);
    CHECK(continuousMotion(app) == 0);
    CHECK(scrolling(app) == 0);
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
    ProbeSequence live(app), disabled(app, false);
    auto light      = dark();
    const auto grid = raySettings().grid;
    disabled.apply(light, grid);
    CHECK(!light.probe_rays && !disabled.submitted());
    live.apply(light, grid);
    CHECK(!live.submitted() && live.update.reset_history && live.request.settings.pass == 0);
    CHECK(app.render({}, {}, {}, light) && live.submitted() && !live.submitted());
    live.apply(light, grid);
    CHECK(!live.update.reset_history && live.request.settings.pass == 1);
    live.reset();
    live.apply(light, grid);
    CHECK(live.update.reset_history && live.request.settings.pass == 0);
    CHECK(placement(app, false) == 0);
    CHECK(parity(app) == 0);
    CHECK(grazing(app) == 0);
    CHECK(blockers(app) == 0);
    CHECK(posed(app) == 0);
    CHECK(weightedJoints(app) == 0);
    CHECK(styles(app) == 0);
    CHECK(translated(app) == 0);
    CHECK(fastChanges(app) == 0);
    CHECK(continuousMotion(app) == 0);
    CHECK(scrolling(app) == 0);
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
