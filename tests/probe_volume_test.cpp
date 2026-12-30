#include <limits>

#include "../tools/path_scenes.h"
#include "path_test.h"

namespace {
using namespace test;
constexpr Vec3 up{0, 1, 0}, forward{0, 0, 1};

int lookup() {
    ProbeGrid grid;
    CHECK(grid.size() == 8 && grid.center(3) == Vec3{1, 1, 0});
    auto bad   = grid;
    bad.counts = {2, 2, 1};
    CHECK(rejects([&] { bad.size(); }));
    bad.counts = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    CHECK(rejects([&] { bad.size(); }));
    bad         = grid;
    bad.spacing = 0;
    CHECK(rejects([&] { bad.size(); }));
    bad          = grid;
    bad.origin.y = std::numeric_limits<float>::infinity();
    CHECK(rejects([&] { bad.size(); }));
    CHECK(rejects([&] { ProbeVolume v(grid, {}); }));
    std::vector<Probe> data(8);
    for (unsigned i = 0; i < 8; ++i) {
        data[i].distance.fill({2, 4});
        for (unsigned j = 0; j < data[i].light.size(); ++j) {
            const auto dir = ProbeVolume::direction(j, Probe::light_side);
            CHECK(close(dot(dir, dir), 1));
            data[i].light[j] = {{float(i & 1), 1, 0}, white + dir, {0, .1f, 0}};
        }
    }
    // A wall at z=.375 should receive almost exclusively the front layer.
    // Tangential motion must not revive the dark probes behind that plane.
    auto layers = data;
    for (size_t i = 0; i < layers.size(); ++i)
        for (auto& light : layers[i].light)
            light.sky = i < 4 ? Vec3{} : white;
    const ProbeVolume slab(grid, std::move(layers));
    for (int j = 0; j <= 16; ++j) {
        const auto p = slab.lookup({j / 16.f, .3f, .375f}, forward, forward);
        CHECK(p.covered && p.light.sky.x > .99f);
    }
    const ProbeVolume volume(grid, data);
    auto at = [&](Vec3 p, Vec3 n) { return volume.lookup(p, n, up); };
    const Vec3 center{.5f, .38f, .5f};
    auto found = at(center, forward);
    CHECK(found.covered && found.weight > 0);
    CHECK(close(found.light.sky, {.5f, 1, 0}));
    CHECK(found.light.bounce.z > 1.9f && at(center, forward * (-1)).light.bounce.z < .1f);
    CHECK(close(at({-.5f, .3f, 0}, up).light.sky, {0, 1, 0}));
    CHECK(close(at({1.5f, 1.5f, 1.5f}, up).light.sky, {1, 1, 0}));
    CHECK(!at({1.501f, 0, 1}, up).covered && !at(center, {}).covered);
    // The four corners meet at the south pole. Both sides of a folded edge
    // must address the same filtered texels.
    for (float y : {0.f, .44f, 1.f}) {
        const auto a = at(center, {-.000001f, y, -1}), b = at(center, {.000001f, y, -1});
        CHECK(close(a.light.bounce, b.light.bounce, .00001f));
    }
    for (unsigned i = 0; i < 8; i += 2)
        data[i].distance.fill({.25f, .0625f});
    const ProbeVolume wall(grid, data);
    auto visible = wall.lookup(center, up, up);
    CHECK(visible.covered && close(visible.light.sky, {1, 1, 0}));
    for (auto& p : data)
        p.distance.fill({.25f, .0625f});
    const auto blocked = ProbeVolume(grid, data).lookup(center, up, up);
    CHECK(blocked.covered && blocked.weight == 0 && blocked.light.total() == Vec3{});
    data[2].distance[0] = {3, 8};
    CHECK(rejects([&] { ProbeVolume v(grid, data); }));
    data[2].distance[0]    = {3, 9};
    data[7].light[1].sky.z = std::numeric_limits<float>::quiet_NaN();
    CHECK(rejects([&] { ProbeVolume v(grid, data); }));
    return 0;
}

int sky() {
    Scene empty;
    const Vec3 blue{.1f, .2f, .5f};
    empty.panorama       = {1, 1, {blue}};
    Lighting lighting    = dark();
    lighting.environment = 2;
    PathTracer tracer(std::move(empty), 2);
    tracer.render({}, lighting, center(), 3);
    const auto before = tracer.stats();
    const ProbeGrid grid{{-1, -1, -1}, 2};
    const auto volume = tracer.fill_probes(grid, lighting);
    CHECK(tracer.stats().samples == before.samples && tracer.stats().rays == before.rays);
    CHECK(close(tracer.image().pixels[0], blue * 2));
    CHECK(tracer.image(Layer::diffuse_sky).pixels[0] == Vec3{});
    CHECK(tracer.image(Layer::reflected_specular).pixels[0] == Vec3{});
    CHECK(ProbeSettings::rays_per_probe == 64);
    for (const auto& p : volume->data()) {
        for (auto c : p.light) {
            CHECK(close(c.sky, blue * 2));
            CHECK(c.bounce == Vec3{} && c.emitters == Vec3{});
        }
        for (auto m : p.distance)
            CHECK(close(m.mean, 4) && close(m.square, 16));
    }
    lighting.probes      = volume;
    lighting.exposure    = 10;
    lighting.effect.slot = 2;
    CHECK(close(tracer.fill_probes(grid, lighting)->lookup({}, up, up).light.total(), blue * 2));
    CHECK(rejects([&] { tracer.fill_probes(grid, lighting, {0}); }));
    CHECK(rejects([&] { tracer.fill_probes(grid, lighting, {1, 0, 65}); }));
    CHECK(tracer.stats().samples == 3);
    return 0;
}

int split() {
    Scene scene;
    add(scene, -1).material.metallic = 1;
    scene.panorama                   = {1, 1, {white}};
    PathTracer tracer(std::move(scene));
    Lighting lighting    = dark();
    lighting.environment = 1;
    tracer.render({}, lighting, center(), 256);
    CHECK(tracer.image(Layer::diffuse_sky).pixels[0] == Vec3{});
    CHECK(tracer.image(Layer::reflected_specular).pixels == tracer.image().pixels);
    for (bool area : {false, true}) {
        ModelInfo info;
        Lighting l;
        auto room = reference::room(area, info, l);
        PathTracer a(room, 1), b(std::move(room), 4);
        const ProbeGrid grid{{-.75f, .25f, -.75f}, .5f, {4, 4, 4}};
        const auto v = a.fill_probes(grid, l, {3, 31, 2});
        const auto w = b.fill_probes(grid, l, {3, 31, 2});
        float energy = 0, glow = 0;
        for (size_t i = 0; i < v->data().size(); ++i) {
            const auto& p = v->data()[i];
            const auto& q = w->data()[i];
            for (size_t k = 0; k < p.light.size(); ++k) {
                const auto& c = p.light[k];
                CHECK(c.sky == Vec3{} && c.bounce == q.light[k].bounce &&
                      c.emitters == q.light[k].emitters);
                energy += c.bounce.x;
                glow += c.emitters.x;
            }
            for (size_t k = 0; k < p.distance.size(); ++k)
                CHECK(p.distance[k].mean == q.distance[k].mean &&
                      p.distance[k].square == q.distance[k].square);
        }
        CHECK(energy > 0 && (area ? glow > 0 : glow == 0));
        l.probes = v;  // The independent camera estimator must ignore the volume.
        Settings s{16, 16, 133, 3, 1};
        const auto eye = info.views.front().camera;
        a.render(eye, l, s, 64);
        l.probes.reset();
        b.render(eye, l, s, 64);
        const auto beauty = a.image(), direct = a.image(Layer::primary),
                   sky = a.image(Layer::diffuse_sky), bounce = a.image(Layer::diffuse_bounce),
                   emitter = a.image(Layer::diffuse_emitters),
                   spec    = a.image(Layer::reflected_specular);
        CHECK(beauty.pixels == b.image().pixels);
        float diffuse = 0, panel = 0;
        for (size_t i = 0; i < beauty.pixels.size(); ++i) {
            CHECK(close(beauty.pixels[i],
                        direct.pixels[i] + sky.pixels[i] + bounce.pixels[i] + emitter.pixels[i] +
                            spec.pixels[i],
                        .00005f));
            diffuse += bounce.pixels[i].x;
            panel += emitter.pixels[i].x;
            CHECK(sky.pixels[i] == Vec3{});
        }
        CHECK(diffuse > 0 && (area ? panel > 0 : panel == 0));
    }
    return 0;
}

int quadrature() {
    // Independent integration over a square, first as an emitter, then
    // as a rough unit conductor lit by a point at the probe center.
    constexpr int steps    = 160;
    constexpr float radius = .65f, step = 2 * radius / steps;
    const Vec3 normal = ProbeVolume::direction(0, Probe::light_side);
    double emitter = 0, reflection = 0;
    for (int y = 0; y < steps; ++y)
        for (int x = 0; x < steps; ++x) {
            const Vec3 p{(x + .5f) * step - radius, (y + .5f) * step - radius, -1};
            const double inv2 = 1 / dot(p, p), cosine = std::sqrt(inv2);
            const double projected = dot(normal, p) * cosine;
            const double omega     = step * step * cosine * inv2;
            emitter += projected * omega / pi;
            // For a roughness-one conductor f*cos=cosine/(pi*(1+cosine)^2).
            reflection +=
                projected * omega / pi * (4 * cosine * inv2 / ((1 + cosine) * (1 + cosine)));
        }
    Scene scene;
    auto& surface             = add(scene, -1, radius);
    surface.material.emissive = white;
    surface.material.metallic = 1;
    PathTracer tracer(std::move(scene), 2);
    auto light = dark();
    PointLight lamp{{}, white * (4 * pi)};
    light.points = {&lamp, 1};
    const ProbeGrid grid{{}, 1};
    const auto zero = tracer.fill_probes(grid, light, {16, 3, 0});
    CHECK(zero->data()[0].light[0].bounce == Vec3{});
    const auto volume  = tracer.fill_probes(grid, light, {512, 3, 1});
    const auto& result = volume->data()[0].light[0];
    std::cout << "Emitter quadrature " << emitter << " sampled " << result.emitters.x
              << " point quadrature " << reflection << " sampled " << result.bounce.x << "\n";
    CHECK(close(result.emitters, white * float(emitter), .005f));
    CHECK(close(result.bounce, white * float(reflection), .005f));
    return 0;
}

int partition() {
    Scene scene;
    auto& wall             = add(scene, 0, 100);
    wall.material.emissive = {2, 0, 0};
    PathTracer t(std::move(scene), 1);
    const auto volume = t.fill_probes({{-.5f, -.5f, .1f}, 1}, dark(), {4});
    const auto& p     = volume->data().front();
    CHECK(p.distance[0].mean < .2f && p.distance[0].square < .04f);
    CHECK(close(p.distance[65].mean, 2, .002f));
    const auto front = volume->lookup({0, 0, .15f}, forward * (-1), forward);
    const auto back  = volume->lookup({0, 0, -.25f}, forward * (-1), forward * (-1));
    CHECK(front.covered && front.light.emitters.x > 1.7f);
    std::cout << "Wall front " << front.light.emitters.x << " weight " << front.weight << " back "
              << back.light.emitters.x << " weight " << back.weight << "\n";
    CHECK(back.covered && back.light.emitters.x < .01f);
    return 0;
}
}  // namespace

int main() {
    return lookup() || sky() || split() || quadrature() || partition();
}
