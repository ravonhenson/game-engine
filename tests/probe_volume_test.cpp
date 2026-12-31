#include <limits>

#include "../tools/path_scenes.h"
#include "path_test.h"

namespace {
using namespace test;
constexpr Vec3 up{0, 1, 0}, forward{0, 0, 1};

int nested() {
    constexpr std::array<uint32_t, 3> dims{8, 8, 8};
    const auto grid = ProbeGrid::around({}, 1, dims, 3);
    CHECK(grid.size() == 1536 && grid.level(1).spacing == 2 && grid.level(2).spacing == 4);
    CHECK(grid.center(0) == Vec3{-3, -3, -3} && grid.center(512) == Vec3{-6, -6, -6});
    const auto subcell = ProbeGrid::around({.99f, .99f, .99f}, 1, dims, 3);
    CHECK(grid.origin == subcell.origin &&
          ProbeOverlap::between(grid, subcell).retained == grid.size());
    const auto one = ProbeGrid::around({}, 1, dims, 1);
    CHECK(ProbeOverlap::between(grid, one).retained == one.size());
    CHECK(ProbeOverlap::between(one, ProbeGrid::around({1, 0, 0}, 1, dims, 1)).retained == 448);
    CHECK(rejects([&] { ProbeGrid::around({}, 1, dims, 0); }));
    CHECK(rejects([&] { ProbeGrid::around({}, 1, dims, ProbeGrid::max_levels + 1); }));
    CHECK(rejects([&] { ProbeGrid::around({1.e12f, 0, 0}, 1, dims, 3); }));
    CHECK(rejects([&] { ProbeGrid::around({}, 1, {70, 70, 70}, 6); }));
    auto bad = grid;
    bad.origin.z += .2f;
    CHECK(rejects([&] { bad.size(); }));
    bad = grid;
    bad.focus->x += 1;
    CHECK(rejects([&] { bad.size(); }));
    // Compare the integer remap to a brute-force match by world center and
    // spacing, including negative coordinates, cuts and a zoom in both directions.
    const auto verify = [](const ProbeGrid& a, const ProbeGrid& b) {
        const auto m      = ProbeOverlap::between(a, b);
        uint32_t retained = 0;
        for (uint32_t i = 0; i < a.size(); ++i) {
            const auto p   = a.center(i);
            uint32_t index = UINT32_MAX;
            for (uint32_t j = 0, n = b.size(); j < n; ++j)
                if (p == b.center(j) && a.spacing_at(i) == b.spacing_at(j)) {
                    index = j;
                    break;
                }
            CHECK(m.previous_index(a, i) == index);
            retained += index != UINT32_MAX;
        }
        CHECK(m.retained == retained && m.previous_index(a, a.size()) == UINT32_MAX);
        return 0;
    };
    for (auto focus : {Vec3{}, Vec3{524288, -524288, 262144}}) {
        const auto initial = ProbeGrid::around(focus, .25f, {5, 4, 6}, 4);
        for (auto next : {ProbeGrid::around(focus + Vec3{.26f, -.2f, .5f}, .25f, {5, 4, 6}, 4),
                          ProbeGrid::around(focus, .5f, {5, 4, 6}, 3),
                          ProbeGrid::around(focus + Vec3{-100, 50, -80}, .25f, {5, 4, 6}, 4)}) {
            CHECK(!verify(initial, next) && !verify(next, initial));
        }
    }
    // A decimal spacing does not divide a large world coordinate exactly.
    // Verify the physical centers as well as the integer history addresses.
    for (const auto step : {.1f, .2f, .37f}) {
        const Vec3 p{524288, -524288, 262144};
        const auto a       = ProbeGrid::around(p, step, {12, 8, 6}, 3);
        const auto b       = ProbeGrid::around(p + Vec3{step, -step, step}, step, a.counts, 3);
        const auto overlap = ProbeOverlap::between(b, a);
        CHECK(overlap.retained && overlap.retained < b.size());
        unsigned matched = 0;
        for (uint32_t i = 0, n = b.size(); i < n; ++i) {
            const auto level = i / b.cells_per_level();
            CHECK(b.center(i) == b.level(level).center(i % b.cells_per_level()));
            const auto old = overlap.previous_index(b, i);
            if (old == UINT32_MAX) continue;
            CHECK(b.center(i) == a.center(old));
            ++matched;
        }
        CHECK(matched == overlap.retained);
        // Paint each world center with a different value. A stationary
        // receiver in the common interior must see the same interpolation.
        const auto sample = [&](const ProbeGrid& g) {
            std::vector<Probe> data(g.size());
            for (uint32_t i = 0; i < data.size(); ++i) {
                const auto c = g.center(i) + p * -1.f;
                data[i].distance.fill({8, 64});
                for (auto& l : data[i].light)
                    l.sky = {12 + c.x, 12 + c.y, 12 + c.z};
            }
            return ProbeVolume(g, std::move(data)).lookup_relative(p, {.01f, .02f, .03f}, up, up);
        };
        const auto before = sample(a), after = sample(b);
        CHECK(before.weight > 0 && after.weight > 0 &&
              close(before.light.sky, after.light.sky, .00002f));
    }
    std::vector<Probe> cells(grid.size());
    constexpr Vec3 colors[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (uint32_t i = 0; i < grid.size(); ++i) {
        cells[i].distance.fill({16, 256});
        for (auto& l : cells[i].light)
            l.sky = colors[i / 512];
    }
    const ProbeVolume volume(grid, cells);
    auto sample = [&](float x) { return volume.lookup({x, 0, 0}, up, up); };
    CHECK(close(sample(0).light.sky, colors[0]));
    CHECK(close(sample(2.625f).light.sky, {.5f, .5f, 0}));
    CHECK(close(sample(3.5f).light.sky, colors[1]));
    CHECK(close(sample(5.25f).light.sky, {0, .5f, .5f}));
    CHECK(close(sample(7).light.sky, colors[2]));
    CHECK(sample(18).covered && !sample(18.001f).covered);
    for (float edge : {1.75f, 3.5f, 7.f}) {
        CHECK(close(sample(edge - .001f).light.sky, sample(edge + .001f).light.sky, .0001f));
    }
    // With one field per level the same receiver must not pop as the
    // lattice crosses a cell. A new fine level can sample the previous coarse one.
    auto crossing = [&](float x) {
        const ProbeVolume v(ProbeGrid::around({x, 0, 0}, 1, dims, 3), cells);
        return v.lookup({3.625f, 0, 0}, up, up).light.sky;
    };
    CHECK(close(crossing(.9999f), crossing(1.0001f), .0003f));
    // A changing cell must not flash through the fade. Keep the receiver
    // still and put all the light in just the arriving or departing column.
    const auto edgeField = [&](float x, float column, float receiver, Vec3 ng) {
        auto g = ProbeGrid::around({x, 0, 0}, 1, dims, 2);
        std::vector<Probe> values(g.size());
        for (uint32_t i = 0; i < g.cells_per_level(); ++i) {
            values[i].distance.fill({16, 256});
            if (g.center(i).x == column)
                for (auto& l : values[i].light)
                    l.sky = white;
        }
        return ProbeVolume(g, std::move(values)).lookup({receiver, 0, 0}, up, ng).light.sky;
    };
    for (float side : {-1.f, 1.f}) {
        for (float offset : {-.08f, .2f}) {
            const auto at = [&](float x) {
                return edgeField(x, 1 + side * 4, 1 + side * (3 + offset), {side, 0, 0});
            };
            CHECK(close(at(.99999f), at(1.00001f), .0001f));
        }
    }
    const ProbeReprojection zoom(ProbeGrid::around({}, .5f, dims, 4), grid);
    CHECK(close(volume.lookup({}, up, up, {}, &zoom).light.sky, colors[0]));
    for (size_t i = 0; i < 512; ++i)
        cells[i].placement.state = ProbeState::inactive;
    const ProbeVolume blocked(grid, cells);
    CHECK(blocked.lookup({}, up, up).light.sky == Vec3{});
    CHECK(close(blocked.lookup({2.625f, 0, 0}, up, up).light.sky, {0, .5f, 0}));
    cells[1].samples.sources = 0;
    CHECK(rejects([&] { ProbeVolume v(grid, cells); }));
    cells[1].samples.sources  = 1;
    cells[1].samples.recovery = .5f;
    CHECK(rejects([&] { ProbeVolume v(grid, cells); }));
    cells[1].samples.recovery = 0;
    cells[1].samples.light    = 0;
    CHECK(rejects([&] { ProbeVolume v(grid, cells); }));
    return 0;
}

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
    for (float invalid : {-1.f, 1.1f, std::numeric_limits<float>::quiet_NaN()}) {
        data[0].light[0].sky_occlusion = invalid;
        CHECK(rejects([&] { ProbeVolume v(grid, data); }));
    }
    data[0].light[0].sky_occlusion = 0;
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

int groundedSolid() {
    // Both closed blocks share their lower face with the floor. The floor
    // and block have opposite winding. Either can win five equal-depth hits.
    ModelInfo info;
    auto light = dark();
    const PathTracer room(reference::room(false, info, light), 2);
    const float spacing = 2.f / (20 - 1.75f);
    const auto origin   = Vec3{0, 1, 0} + Vec3{19, 19, 19} * (-.5f * spacing);
    const ProbeRaySettings cfg{{origin, spacing, {20, 20, 20}}};
    const auto cells = room.place_probes(cfg);
    // One center in the tall block and two in the short one.
    for (uint32_t i : {2446, 4852, 4853})
        CHECK(cells[i].state == ProbeState::inactive);
    return 0;
}

int locations() {
    using enum ProbeState;
    ProbeGrid grid;
    std::vector<Probe> data(grid.size());
    for (auto& p : data) {
        p.placement.state = inactive;
        p.light.fill({white * 12});
        p.distance.fill({2, 4});
    }
    const Vec3 pos{.5f, 0, 0};
    auto sample = [&] { return ProbeVolume(grid, data).lookup(pos, up, up); };
    auto empty  = sample();
    CHECK(empty.covered && !empty.weight && empty.light.total() == Vec3{});
    auto& p     = data[0];
    p.placement = {};
    p.light.fill({white});
    p.distance.fill({.3f, .09f});
    CHECK(!sample().weight);
    // The displaced origin is closer and in front of the receiver.
    p.placement = {{.35f, .2f, 0}, relocated};
    const ProbeVolume volume(grid, data);
    CHECK(volume.counts() == ProbeCounts{0, 1, 7});
    CHECK(sample().weight > .35f && close(sample().light.sky, white));
    std::array<ProbePlacement, 8> current{};
    CHECK(!volume.lookup(pos, up, up, current).weight);
    current[0] = p.placement;
    CHECK(close(volume.lookup(pos, up, up, current).light.sky, white));
    current[0].offset.x -= .01f;
    CHECK(!volume.lookup(pos, up, up, current).weight);
    CHECK(rejects([&] { volume.lookup(pos, up, up, {current.data(), 1}); }));
    p.distance.fill({2, 4});
    p.placement.offset.y = -.2f;
    CHECK(sample().weight > 0 && sample().weight < .003f);
    for (auto invalid :
         {ProbePlacement{{.01f, 0, 0}, valid}, ProbePlacement{{}, relocated},
          ProbePlacement{{.4f, .4f, 0}, relocated}, ProbePlacement{{}, ProbeState(3)},
          ProbePlacement{{std::numeric_limits<float>::quiet_NaN(), 0, 0}, relocated}}) {
        p.placement = invalid;
        CHECK(rejects([&] { sample(); }));
    }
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
            CHECK(close(c.sky, blue * 2) && c.sky_occlusion == 0);
            CHECK(c.bounce == Vec3{} && c.emitters == Vec3{});
        }
        for (auto m : p.distance)
            CHECK(close(m.mean, 4) && close(m.square, 16));
    }
    const auto nested  = ProbeGrid::around({}, .5f, {3, 4, 5}, 4);
    const auto skyGrid = tracer.fill_probes(nested, lighting, {1, 23, 1, true});
    for (uint32_t i = 0; i < nested.size(); ++i) {
        const auto& cell  = skyGrid->data()[i];
        const float limit = 2 * nested.spacing_at(i);
        CHECK(close(cell.light[0].sky, blue * 2) && close(cell.distance[0].mean, limit) &&
              close(cell.distance[0].square, limit * limit));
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
    const auto near = t.fill_probes({{-.5f, -.5f, .0005f}, 1}, dark(), {8, 156, 0, true});
    CHECK(near->counts() == ProbeCounts{4, 4, 0});
    for (int i = 0; i <= 8; ++i) {
        const float x       = i / 8.f - .5f;
        const auto frontLit = near->lookup({x, 0, .15f}, forward * (-1), forward);
        const auto blocked  = near->lookup({x, 0, -.25f}, forward * (-1), forward * (-1));
        CHECK(frontLit.light.emitters.x > 1.7f);
        CHECK(blocked.covered && blocked.light.total() == Vec3{});
    }
    return 0;
}
}  // namespace

int main() try {
    return nested() || lookup() || groundedSolid() || locations() || sky() || split() ||
           quadrature() || partition();
} catch (const std::exception& e) {
    std::cerr << "Unexpected error while checking probe volumes: " << e.what() << '\n';
    return 1;
}
