#include <random>

#include "path_test.h"
#include "world.h"
namespace {
using namespace test;
using namespace engine::trace::detail;

int placement() {
    Scene scene;
    auto tile = panel();
    tile.indices.insert(tile.indices.end(), {0, 0, 1});  // A zero-area triangle is harmless.
    const auto handle = scene.add_mesh(tile);
    for (int i = 0; i < 25; ++i) {
        Draw d;
        d.mesh         = handle;
        d.object_id    = {uint32_t(i + 1)};
        auto m         = model_matrix({(i % 5 - 2) * 1.7f, (i / 5 - 2) * 1.8f, -6 - .25f * i},
                                      {i % 2 ? .9f : -.92f, .8f, .63f}, .35f * (i % 3 - 1));
        m[4]           = .31f;
        d.world_matrix = m;
        scene.draws.push_back(d);
    }
    const auto instances = scene.draws;
    Stats stats;
    World world(std::move(scene), stats);
    CHECK(stats.instances == 25 && stats.triangles == 50 && stats.unique_triangles == 2 &&
          stats.skipped_degenerate == 1);
    std::mt19937 gen(4411);
    std::uniform_real_distribution<float> random(-1.f, 1.f);
    Sampler sampler{771};
    size_t hits = 0;
    for (int trial = 0; trial < 4000; ++trial) {
        // Independent ray/plane check against the finite, sheared rectangles.
        const Ray ray{{random(gen), random(gen), 0}, unit({random(gen), random(gen), -1}), .02f};
        const float farT = trial % 2 ? 8.f : 30.f;
        float best       = farT;
        uint32_t id      = 0;
        for (auto& d : instances) {
            const auto matrix = d.matrix();
            const auto a = affine::column(matrix, 0), b = affine::column(matrix, 1);
            const auto n  = cross(a, b);
            const float t = dot(affine::origin(matrix) - ray.origin, n) / dot(ray.direction, n);
            if (!(t >= ray.tmin && t < best)) continue;
            const auto p  = ray.origin + ray.direction * t - affine::origin(matrix);
            const float x = dot(cross(p, b), n) / dot(n, n), y = dot(cross(a, p), n) / dot(n, n);
            if (std::abs(x) > 1 || std::abs(y) > 1) continue;
            id   = d.object_id.value;
            best = t;
        }
        Hit hit{};
        CHECK(world.intersect(ray, farT, sampler, hit) == (id != 0));
        if (!id) continue;
        ++hits;
        CHECK(close(hit.bary.t, best, .0001f));
        CHECK(close(world_point(hit), ray.origin + ray.direction * best, .0001f));
        CHECK(dot(shade(hit, -ray.direction).geometric, ray.direction) < 0);
    }
    CHECK(hits > 500);
    // The central ray is exactly on the diagonal shared by two triangles.
    Hit center;
    CHECK(world.intersect({{}, {0, 0, -1}}, 20, sampler, center));
    CHECK(close(center.bary.t, 9.f));
    return 0;
}
int clipping() {
    Scene scene;
    auto& d          = add(scene, -2);
    d.material.unlit = true;
    d.material.tint  = {.25f, .4f, 1};
    PathTracer tracer(std::move(scene), 1);
    Camera eye;
    auto settings = center();
    tracer.render(eye, dark(), settings, 3);
    CHECK(tracer.coverage()[0] == 1 && close(tracer.image().pixels[0], {.25f, .4f, 1}));
    eye.nearest = 2.1f;
    tracer.render(eye, dark(), settings, 1);
    CHECK(tracer.stats().samples == 1 && tracer.coverage()[0] == 0);
    eye.nearest  = .1f;
    eye.farthest = 2;
    tracer.render(eye, dark(), settings, 1);
    CHECK(tracer.coverage()[0] == 0);
    eye.farthest = 2.01f;
    eye.yaw      = .12f;
    tracer.render(eye, dark(), settings, 1);
    CHECK(tracer.coverage()[0] == 0);
    eye.yaw         = 0;
    settings.width  = 3;
    settings.height = 3;
    tracer.render(eye, dark(), settings, 1);
    // The corner sample is farther than 2.01 along the ray but inside the far plane.
    CHECK(tracer.coverage()[0] == 1);
    CHECK(close(camera_direction(eye, 8, 6, 4, 3), {0, 0, -1}));
    return 0;
}
int grid() {
    Scene scene;
    auto& d          = add(scene, -2, .71f);
    d.position.x     = .12f;
    d.position.y     = .09f;
    d.yaw            = .4f;
    d.material.unlit = true;
    d.material.tint  = {.5f, .2f, .1f};
    PathTracer a(scene, 2), b(scene, 1);
    Camera eye;
    for (unsigned n : {2u, 4u, 8u}) {
        a.render(eye, dark(), {11, 9, 1, 0, n}, n * n);
        b.render(eye, dark(), {11 * n, 9 * n, 1, 0, 1}, 1);
        auto grid = a.image(), large = b.image();
        for (unsigned y = 0; y < 9; ++y)
            for (unsigned x = 0; x < 11; ++x) {
                Vec3 sum{};
                for (unsigned j = 0; j < n; ++j)
                    for (unsigned i = 0; i < n; ++i)
                        sum += large.pixels[(y * n + j) * 11 * n + x * n + i];
                CHECK(close(grid.pixels[y * 11 + x], sum / float(n * n)));
            }
    }
    CHECK(rejects([&] { a.render(eye, dark(), {11, 9, 1, 0, 3}, 9); }));
    return 0;
}
int progress() {
    Scene scene;
    add(scene, -1, 3);
    add(scene, 1, 2).material.emissive = {2, 1, .5f};
    PathTracer oneThread(scene, 1), manyThreads(scene, 4);
    Settings s{23, 19, 25, 3, 0};
    auto l        = dark();
    l.environment = 1;
    manyThreads.render({}, l, s, 3);
    manyThreads.render({}, l, s, 14);
    oneThread.render({}, l, s, 17);
    CHECK(manyThreads.stats().samples == 17 && oneThread.stats().rays == manyThreads.stats().rays);
    for (auto layer :
         {Layer::beauty, Layer::direct, Layer::environment, Layer::indirect, Layer::unoccluded_sky})
        CHECK(oneThread.image(layer).pixels == manyThreads.image(layer).pixels);
    auto beauty = oneThread.image(), direct = oneThread.image(Layer::direct),
         sky = oneThread.image(Layer::environment), indirect = oneThread.image(Layer::indirect),
         open     = oneThread.image(Layer::unoccluded_sky);
    float removed = 0;
    for (size_t i = 0; i < beauty.pixels.size(); ++i) {
        CHECK(close(beauty.pixels[i], direct.pixels[i] + sky.pixels[i] + indirect.pixels[i]));
        CHECK(open.pixels[i].x >= sky.pixels[i].x);
        removed += open.pixels[i].x - sky.pixels[i].x;
    }
    CHECK(removed > 1);
    auto changed = [&](Settings next) {
        manyThreads.render({}, l, next, 2);
        return manyThreads.stats().samples == 2;
    };
    ++s.seed;
    CHECK(changed(s));
    s.pixel_grid = 1;
    CHECK(changed(s));
    --s.height;
    CHECK(changed(s));
    ++s.bounces;
    CHECK(changed(s));
    l.sun_radiance = {1, 1, 1};
    CHECK(changed(s));
    manyThreads.reset();
    CHECK(!manyThreads.stats().samples && manyThreads.image().pixels.empty() &&
          manyThreads.coverage().empty());
    manyThreads.render({}, l, s, 1);
    manyThreads.set_scene({});
    CHECK(!manyThreads.stats().samples && !manyThreads.stats().instances);
    manyThreads.render({}, l, s, 2);
    CHECK(peak(manyThreads.image().pixels[0]) > 0 && manyThreads.coverage()[0] == 0);
    auto invalid                          = scene;
    invalid.meshes.front().indices.back() = 999;
    CHECK(rejects([&] { manyThreads.set_scene(std::move(invalid)); }));
    CHECK(manyThreads.stats().samples == 2);
    CHECK(rejects([&] { manyThreads.render({}, l, s, 0); }));
    CHECK(rejects([&] { manyThreads.render({}, l, {0, 4}, 1); }));
    CHECK(rejects([&] { manyThreads.render({}, l, {2, 3, 4, 65}, 1); }));
    invalid                          = scene;
    invalid.draws[0].mesh.generation = 3;
    CHECK(rejects([&] { manyThreads.set_scene(invalid); }));
    invalid                          = scene;
    invalid.draws[0].material.effect = EffectId{1};
    CHECK(rejects([&] { manyThreads.set_scene(invalid); }));
    invalid                  = scene;
    invalid.draws[0].scale.x = 0;
    CHECK(rejects([&] { manyThreads.set_scene(invalid); }));
    return 0;
}
}  // namespace
int main() {
    return placement() || clipping() || grid() || progress();
}
