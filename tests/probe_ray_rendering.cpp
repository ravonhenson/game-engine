#include <algorithm>
#include <limits>
#include <string_view>

#include "engine/affine.h"
#include "engine/engine.h"
#include "probe_ray_scene.h"

namespace {
using namespace test;
bool hasStep(const Engine& app, std::string_view label) {
    const auto g = app.inspect_graph();
    return std::ranges::any_of(g.plan.steps, [&](const auto& p) { return p.name == label; });
}
bool matches(const std::vector<ProbeRayHit>& gpu, const std::vector<ProbeRayHit>& reference) {
    if (gpu.size() != reference.size()) return false;
    unsigned errors = 0;
    for (size_t i = 0; i < gpu.size(); ++i) {
        const auto& a = gpu[i];
        const auto& b = reference[i];
        if (!b.hit() && a == ProbeRayHit{}) continue;
        if (a.hit() == b.hit() && a.draw_index == b.draw_index && a.primitive == b.primitive &&
            a.object_id == b.object_id && a.material_id == b.material_id && a.mask == b.mask &&
            a.front_face == b.front_face &&
            close(a.distance, b.distance, .00002f * std::max(1.f, b.distance)) &&
            close(a.normal, b.normal, .00002f) && close(a.u, b.u, .00002f) &&
            close(a.v, b.v, .00002f))
            continue;
        if (++errors <= 4)
            std::cerr << "ray " << i << " GPU/CPU draws " << a.draw_index << "/" << b.draw_index
                      << " primitives " << a.primitive << "/" << b.primitive << " t " << a.distance
                      << "/" << b.distance << " u " << a.u << "/" << b.u << " v " << a.v << "/"
                      << b.v << " n.z " << a.normal.z << "/" << b.normal.z << "\n";
    }
    std::cout << gpu.size() << " probe rays, " << errors << " differences\n";
    return !errors;
}

int revisions(Engine& app) {
    constexpr std::array<uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
    std::array<SurfaceVertex, 4> vertices{{{{-1, -1, 0}, {0, 0, 1}},
                                           {{1, -1, 0}, {0, 0, 1}},
                                           {{1, 1, 0}, {0, 0, 1}},
                                           {{-1, 1, 0}, {0, 0, 1}}}};
    Draw surface;
    CHECK(app.set_mesh(surface.mesh, vertices, indices));
    surface.material.texture     = app.white_texture();
    surface.material.material_id = {30};
    surface.object_id            = {25};
    surface.position.z           = -1;
    auto light                   = dark();
    light.shadows = light.antialiasing = false;
    ProbeRayCapture capture;
    ProbeUpdate update;
    update.classify = false;
    ProbeRayRequest request{raySettings(), nullptr, &update};
    light.probe_rays = &request;
    auto render      = [&] { return app.render({}, std::span(&surface, 1), {}, light); };
    CHECK(render() && app.stats().probe_rays.built_meshes == 1);
    // A new revision can be submitted while the old device addresses are still in flight.
    const auto original = surface.mesh;
    for (auto& vertex : vertices)
        vertex.position.z = 2;
    CHECK(app.set_mesh(surface.mesh, vertices, indices) && surface.mesh == original);
    request.readback = &capture;
    CHECK(render() && app.stats().probe_rays.built_meshes == 1 && app.stats().probe_rays.built_top);
    CHECK(app.stats().probe_rays.change_regions == 2 && app.stats().probe_rays.history_submission);
    request.update = nullptr;
    Scene scene;
    auto& expected                = add(scene, 1);
    expected.object_id            = surface.object_id;
    expected.material.material_id = surface.material.material_id;
    CHECK(matches(capture.hits,
                  PathTracer(scene).trace_probe_rays(request.settings, capture.directions)));
    CHECK(std::ranges::any_of(capture.hits, &ProbeRayHit::hit));
    request.readback = nullptr;
    CHECK(render() && !app.stats().probe_rays.built_meshes && app.stats().probe_rays.built_top);
    CHECK(app.release_mesh(surface.mesh));
    for (auto& vertex : vertices)
        vertex.position.z = 0;
    CHECK(app.set_mesh(surface.mesh, vertices, indices));
    CHECK(surface.mesh.id == original.id && surface.mesh.geometry_id != original.geometry_id);
    const Draw stale{original, surface.material};
    CHECK(!app.render({}, std::span(&stale, 1), {}, light));
    request.readback = &capture;
    CHECK(render() && app.stats().probe_rays.built_meshes == 1);
    expected.position.z = -1;
    CHECK(matches(capture.hits,
                  PathTracer(scene).trace_probe_rays(request.settings, capture.directions)));

    // Camera sees none of these placements. The distant LOD is deliberately different.
    auto nearDraw                = surface;
    nearDraw.ray_mask            = 8;
    nearDraw.position            = {.1f, .16f, 0};
    nearDraw.scale               = {.88f, .84f, 1};
    auto farDraw                 = nearDraw;
    farDraw.position.z           = 10;
    farDraw.material.material_id = {41};
    const std::array models{InstanceModel{nearDraw, farDraw, 0, 2, .5f}};
    std::array people{Instance{{.8f, 0, 1.4f}, .2f, 0, 0, 1.3f, {61}},
                      Instance{{-.75f, .1f, 1.5f}, -.09f, 0, 0, 1.1f, {62}}};
    InstanceScene population{models, people};
    auto instanced = [&] {
        return app.render(Camera{{50, 10, 0}}, std::span(&surface, 1), {}, light, nullptr,
                          population);
    };
    auto compare = [&] {
        scene.draws.resize(1);
        for (const auto& p : people) {
            auto& d                = add(scene, 0);
            d.ray_mask             = nearDraw.ray_mask;
            d.object_id            = p.object_id;
            d.material.material_id = nearDraw.material.material_id;
            const auto m           = model_matrix(p.position, {p.scale, p.scale, p.scale}, p.yaw);
            d.world_matrix         = affine::compose(m, nearDraw.matrix());
        }
        return matches(capture.hits,
                       PathTracer(scene).trace_probe_rays(request.settings, capture.directions));
    };
    CHECK(instanced() && compare());
    CHECK(app.stats().probe_rays.meshes == 1 && !app.stats().probe_rays.built_meshes &&
          app.stats().probe_rays.instances == 3);
    for (uint32_t i = 0; i < 3; ++i)
        CHECK(std::ranges::any_of(capture.hits,
                                  [i](const auto& hit) { return hit.draw_index == i; }));
    people[0].position.z = 2.2f;
    CHECK(instanced() && compare() && app.stats().probe_rays.built_top &&
          !app.stats().probe_rays.built_meshes);
    return 0;
}

int animated(Engine& app) {
    Scene source;
    auto& body                = add(source, 0);
    body.material.material_id = {80};
    body.material.alpha       = {AlphaMode::mask, 1, .5f};
    auto& vertices            = source.meshes.front().vertices;
    for (size_t i = 0; i < vertices.size(); ++i) {
        auto& v  = vertices[i];
        v.joints = {2, 0, 3, 1};
        v.weights =
            i < 2 ? std::array{.5f, .25f, .125f, .125f} : std::array{.125f, .125f, .25f, .5f};
    }
    const auto draws = app.upload_scene(source);
    CHECK(draws.size() == 1);
    const std::array models{InstanceModel{draws[0], draws[0], 0, 3, 100}};
    std::array people{Instance{{-.9f, 0, -1.75f}, 0, 0, 0, .8f, {71}},
                      Instance{{.9f, 0, -1.75f}, 0, 0, 0, .8f, {72}},
                      Instance{{0, 0, 1.75f}, 0, 0, 1, 1.2f, {73}}};
    std::array<Mat4, 8> matrices;
    matrices.fill(affine::identity);
    matrices[0][14] = .5f;
    matrices[1][14] = -.75f;
    matrices[2][14] = 1;
    matrices[6][14] = -1;
    matrices[7][14] = .5f;
    InstanceScene population{models, people, matrices, 4};
    ProbeRayCapture capture;
    ProbeRayRequest request{raySettings(), &capture};
    auto light    = dark();
    light.shadows = light.antialiasing = false;
    light.probe_rays                   = &request;
    auto frame   = [&] { return app.render({}, {}, {}, light, nullptr, population); };
    auto compare = [&] {
        // Independently pose the reference vertices. Use the CPU tracer only
        // after freezing the geometry so a bind-pose fallback fails this test.
        Scene scene;
        for (const auto& p : people) {
            auto mesh = source.meshes.front();
            for (auto& v : mesh.vertices)
                for (size_t k = 0; k < 4; ++k)
                    v.position[2] += matrices[p.pose * 4 + v.joints[k]][14] * v.weights[k];
            auto& d     = scene.draws.emplace_back(body);
            d.mesh      = scene.add_mesh(std::move(mesh));
            d.position  = p.position;
            d.scale     = {p.scale, p.scale, p.scale};
            d.object_id = p.object_id;
        }
        return matches(
            capture.hits,
            PathTracer(std::move(scene)).trace_probe_rays(request.settings, capture.directions));
    };
    for (int slot = 0; slot < 2; ++slot) {
        CHECK(frame() && compare() && hasStep(app, "Skin probe geometry"));
        const auto stats = app.stats().probe_rays;
        CHECK(stats.posed_meshes == 2 && stats.meshes == 2 && stats.built_meshes == 2 &&
              stats.instances == 3 && stats.skinned_vertices == 8);
    }
    for (const auto& p : people)
        CHECK(std::ranges::any_of(capture.hits,
                                  [&](const auto& h) { return h.object_id == p.object_id; }));
    CHECK(frame() && compare() && !app.stats().probe_rays.built_top &&
          !hasStep(app, "Skin probe geometry"));
    auto first      = capture.hits;
    matrices[1][14] = .5f;
    if (app.stats().gpu_geometry) light.geometry = GeometryMode::gpu;
    for (int slot = 0; slot < 2; ++slot) {
        CHECK(frame() && compare() && first != capture.hits);
        const auto stats = app.stats().probe_rays;
        CHECK(stats.skinned_vertices == 4 && stats.built_meshes == 1 && stats.built_top);
    }
    people[2].position.x = .7f;
    light.geometry       = GeometryMode::reference;
    CHECK(frame() && compare() && app.stats().probe_rays.built_top &&
          !app.stats().probe_rays.built_meshes);
    // Reordering instances does not change the set of deformations. The
    // cached geometry must still agree with freshly posed CPU triangles.
    std::swap(people[0], people[2]);
    for (int slot = 0; slot < 2; ++slot)
        CHECK(frame() && compare() && !app.stats().probe_rays.built_meshes &&
              !app.stats().probe_rays.skinned_vertices);
    std::swap(people[0], people[2]);

    // One pose temporarily disappears. Reintroduce it with different joint
    // matrices and ensure a retired slot reuses storage, never stale vertices.
    const auto allocations = app.stats().device_memory.count;
    people[2].pose         = 0;
    for (int slot = 0; slot < 2; ++slot)
        CHECK(frame() && compare() && app.stats().probe_rays.posed_meshes == 1);
    people[2].pose = 1;
    matrices[6][14] += .25f;
    for (int slot = 0; slot < 2; ++slot)
        CHECK(frame() && compare() && app.stats().probe_rays.built_meshes == 1 &&
              app.stats().device_memory.count == allocations);
    matrices[7][14] = std::numeric_limits<float>::quiet_NaN();
    const auto last = app.stats().submitted;
    CHECK(!frame() && app.stats().submitted == last);
    matrices[7][14] = .5f;
    CHECK(frame() && compare());
    return 0;
}

int verify(bool required, bool fallback) {
    Engine app;
    RendererOptions opts;
    opts.probe_rays       = true;
    opts.indexed_textures = false;  // The query path owns an independent mask set.
    CHECK(app.open(128, 96, "Probe ray parity", {}, nullptr, nullptr, opts));
    auto scene = rayScene();
    auto solid = std::make_shared<assets::PreparedImage>();
    const std::array<uint8_t, 4> whitePixel{255, 255, 255, 255};
    solid->texture = assets::prepare_texture(1, 1, assets::TextureUse::color, whitePixel);
    scene.draws[3].material.texture = scene.add_texture({solid});
    auto draws                      = app.upload_scene(scene);
    CHECK(draws.size() == scene.draws.size());
    ProbeRayCapture capture;
    auto& output = capture.hits;
    ProbeRayRequest request{raySettings(), &capture};
    auto light    = dark();
    light.shadows = light.antialiasing = false;
    light.probe_rays                   = &request;
    auto dispatch                      = [&] { return app.render({}, draws, {}, light); };
    if (!app.stats().ray_queries) {
        CHECK(!required);
        CHECK(!dispatch() && !app.stats().submitted);
        light.probe_rays = nullptr;
        CHECK(dispatch() && app.stats().submitted == 1 && !hasStep(app, "Trace probe rays"));
        std::cout << "Ray queries unavailable. Ordinary frame succeeded.\n";
        return fallback ? 0 : 77;
    }
    CHECK(!fallback);
    auto compare = [&] {
        PathTracer reference(scene);
        return matches(output, reference.trace_probe_rays(request.settings)) &&
               matches(output, reference.trace_probe_rays(request.settings, capture.directions));
    };
    CHECK(dispatch() && compare());
    const auto first    = output;
    const auto original = app.stats();
    const auto stats    = original.probe_rays;
    CHECK(stats.probes == 48 && stats.instances == 4 && stats.meshes == 2 &&
          stats.built_meshes == 2 && stats.built_top);
    CHECK(stats.readback && stats.hit_bytes == output.size() * sizeof(ProbeRayHit));
    CHECK(stats.top_bytes && stats.bottom_bytes && stats.scratch_bytes);
    CHECK(stats.surface_bytes_written && stats.descriptors_updated);
    CHECK(hasStep(app, "Build probe hierarchy") && hasStep(app, "Trace probe rays") &&
          hasStep(app, "Read probe hits"));
    // Reuse both immutable BLASes across slots. The TLAS is slot-local.
    request.readback = nullptr;
    CHECK(dispatch());
    CHECK(!app.stats().probe_rays.built_meshes && app.stats().probe_rays.built_top &&
          !hasStep(app, "Read probe hits") && hasStep(app, "Trace probe rays"));
    CHECK(dispatch() && !app.stats().probe_rays.built_top &&
          !hasStep(app, "Build probe hierarchy"));
    CHECK(!app.stats().probe_rays.surface_bytes_written &&
          !app.stats().probe_rays.descriptors_updated);
    request.readback = &capture;
    CHECK(dispatch() && first == output && !app.stats().probe_rays.built_top);
    CHECK(original.uploads.bytes == app.stats().uploads.bytes);

    // Swap the views while keeping the table indices, transforms and descriptor count.
    std::swap(draws[0].material.texture, draws[3].material.texture);
    std::swap(scene.draws[0].material.texture, scene.draws[3].material.texture);
    for (int slot = 0; slot < 2; ++slot) {
        CHECK(dispatch() && compare() && output != first);
        const auto swapped = app.stats().probe_rays;
        CHECK(!swapped.built_top && !swapped.surface_bytes_written && swapped.descriptors_updated);
    }
    // Surface changes should not replace geometric acceleration structures.
    draws[0].material.alpha.cutoff = scene.draws[0].material.alpha.cutoff = .99f;
    draws[1].material.material_id = scene.draws[1].material.material_id = MaterialId{0xfabc1234u};
    CHECK(dispatch() && compare() && first != output && !app.stats().probe_rays.built_top);
    CHECK(app.stats().probe_rays.surface_bytes_written &&
          !app.stats().probe_rays.descriptors_updated);
    draws[1].position.z = scene.draws[1].position.z = -1.6f;
    CHECK(dispatch() && compare() && app.stats().probe_rays.built_top &&
          !app.stats().probe_rays.built_meshes);
    std::swap(draws[0], draws[2]);
    std::swap(scene.draws[0], scene.draws[2]);
    draws[1].ray_mask = scene.draws[1].ray_mask = 17;
    request.settings.mask                       = 17;
    ++request.settings.pass;
    CHECK(dispatch() && compare() && app.stats().probe_rays.built_top &&
          !app.stats().probe_rays.built_meshes);
    request.settings.mask         = 0xff;
    request.settings.max_distance = .1f;
    CHECK(dispatch() && compare() && std::ranges::none_of(output, &ProbeRayHit::hit));
    request.settings                = raySettings();
    const auto preceding            = app.stats().submitted;
    const auto unchanged            = output;
    request.settings.grid.counts[0] = 0;
    CHECK(!dispatch());
    request.settings              = raySettings();
    request.settings.max_distance = std::numeric_limits<float>::quiet_NaN();
    CHECK(!dispatch());
    request.settings      = raySettings();
    auto matrix           = draws[0].world_matrix;
    draws[0].world_matrix = Mat4{};
    CHECK(!dispatch());
    draws[0].world_matrix = matrix;
    CHECK(app.stats().submitted == preceding && unchanged == output);
    CHECK(dispatch() && compare());
    HdrImage withRays, withoutRays;
    CHECK(app.render({}, draws, {}, light, nullptr, {}, &withRays));
    light.probe_rays = nullptr;
    CHECK(app.render({}, draws, {}, light, nullptr, {}, &withoutRays));
    CHECK(!withRays.rgba.empty() && withRays.rgba == withoutRays.rgba);
    CHECK(dispatch() && !hasStep(app, "Trace probe rays") && !app.stats().probe_rays.probes);
    CHECK(app.release_assets());
    draws.clear();
    light.probe_rays = &request;
    CHECK(dispatch() && output.size() == 48 * 64 &&
          std::ranges::none_of(output, &ProbeRayHit::hit));
    CHECK(!app.stats().probe_rays.meshes && app.stats().probe_rays.built_top);
    CHECK(revisions(app) == 0);
    return animated(app);
}
}  // namespace
int main(int argc, char** argv) {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    return verify(mode == "--require-rays", mode == "--expect-fallback");
}
