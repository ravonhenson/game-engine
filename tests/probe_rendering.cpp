#include <algorithm>

#include "engine/engine.h"
#include "path_test.h"
#include "styles.h"

namespace {
using namespace test;
Vec3 rgb(const HdrImage& image, size_t pixel) {
    return {image.rgba[pixel * 4], image.rgba[pixel * 4 + 1], image.rgba[pixel * 4 + 2]};
}
bool inGraph(Engine& app) {
    const auto graph = app.inspect_graph();
    return std::ranges::any_of(graph.plan.resources,
                               [](const auto& r) { return r.name == "Diffuse probes"; });
}

std::shared_ptr<const ProbeVolume> fixture(bool blocked) {
    const ProbeGrid grid{{-1, -.5f, -2.5f}, 1, {3, 2, 2}};
    std::vector<Probe> data(grid.size());
    for (unsigned i = 0; i < grid.size(); ++i) {
        auto& p = data[i];
        if (i == 4 || i == 11)
            p.placement.state = ProbeState::inactive;
        else if (i == 7 || i == 8)
            p.placement = {{-.21f, .12f, -.25f}, ProbeState::relocated};
        for (unsigned j = 0; j < p.distance.size(); ++j) {
            const auto d      = ProbeVolume::direction(j, Probe::distance_side);
            const float range = blocked ? .01f : (i % 3 == 0 ? .28f : 1.4f + .6f * d.x);
            p.distance[j]     = {range, range * range};
        }
        for (unsigned j = 0; j < p.light.size(); ++j) {
            const auto d             = ProbeVolume::direction(j, Probe::light_side);
            p.light[j]               = {{.1f, 0, 0}, (white + d) * (.03f * (i + 1)), {0, 0, .25f}};
            p.light[j].sky_occlusion = .5f + .5f * d.x;
            // Poison inactive neighbors to catch any filtering of stale light.
            if (p.placement.state == ProbeState::inactive) p.light[j].sky = white * 10;
        }
    }
    return std::make_shared<const ProbeVolume>(grid, std::move(data));
}

int parity() {
    Engine app;
    CHECK(app.open(168, 112, "Probe sampling"));
    Scene scene;
    auto& receiver              = add(scene, -2, 8);
    receiver.object_id          = ObjectId::create();
    receiver.material.roughness = .06f;
    const auto draws            = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    Camera camera{};
    Lighting l     = dark();
    l.antialiasing = false;
    l.light_mode   = LightMode::clustered;
    HdrImage color;
    auto capture = [&](LightingView view) {
        l.lighting_view = view;
        return app.render(camera, draws, {}, l, nullptr, {}, &color);
    };
    CHECK(capture(LightingView::beauty));
    CHECK(!inGraph(app) && app.stats().uploads.probe_volumes == 0);
    const auto baseline = color.rgba;
    const auto uploaded = app.stats().uploads.bytes;
    const auto first    = fixture(false);
    CHECK(first->counts() == ProbeCounts{8, 2, 2});
    l.probes = first;
    CHECK(capture(LightingView::beauty) && inGraph(app));
    CHECK(app.stats().uploads.probe_volumes == 1);
    CHECK(app.stats().uploads.bytes - uploaded == first->data().size_bytes());
    const auto beauty = color;
    unsigned inside = 0, outside = 0, blocked = 0;
    for (unsigned y = 0; y < color.height; ++y)
        for (unsigned x = 0; x < color.width; ++x) {
            const auto d = camera_direction(camera, color.width, color.height, x + .5f, y + .5f);
            const Vec3 p = d * (-2 / d.z), n{0, 0, 1};
            const auto result = first->lookup(p, n, n);
            if (!result.covered)
                ++outside;
            else if (!result.weight)
                ++blocked;
            else
                ++inside;
            const auto expected = result.light.total() * .96f;
            const auto measured = rgb(color, y * color.width + x);
            if (!close(expected, measured, .001f))
                std::cerr << "pixel " << x << "," << y << " expected " << expected.x << ","
                          << expected.z << " measured " << measured.x << "," << measured.z << "\n";
            CHECK(close(expected, measured, .001f));
        }
    std::cout << "Probe parity " << inside << " inside, " << outside << " outside, " << blocked
              << " blocked\n";
    CHECK(inside && outside && blocked);
    std::vector<Vec3> sum(beauty.rgba.size() / 4);
    for (auto view : {LightingView::direct, LightingView::diffuse_sky, LightingView::diffuse_bounce,
                      LightingView::diffuse_emitters, LightingView::reflected_specular}) {
        CHECK(capture(view));
        const auto mid = rgb(color, sum.size() / 2 + color.width / 2);
        if (view == LightingView::direct || view == LightingView::reflected_specular)
            CHECK(mid == Vec3{});
        if (view == LightingView::diffuse_sky) CHECK(close(mid, {.096f, 0, 0}, .001f));
        if (view == LightingView::diffuse_emitters) CHECK(close(mid, {0, 0, .24f}, .001f));
        for (size_t i = 0; i < sum.size(); ++i)
            sum[i] = sum[i] + rgb(color, i);
    }
    for (size_t i = 0; i < sum.size(); ++i)
        CHECK(close(sum[i], rgb(beauty, i), .001f));
    CHECK(app.stats().uploads.probe_volumes == 1);
    l.environment = 1;
    l.probes.reset();
    CHECK(capture(LightingView::diffuse_sky));
    const auto sky    = color;
    const auto middle = (color.height / 2) * color.width + color.width / 2;
    CHECK(rgb(sky, middle).x > 0);
    l.probes = fixture(true);
    CHECK(capture(LightingView::diffuse_sky));
    CHECK(rgb(color, middle) == Vec3{} && rgb(color, 0) == rgb(sky, 0));
    CHECK(capture(LightingView::probe_coverage));
    CHECK(rgb(color, middle) == Vec3{1, 0, 0} && rgb(color, 0) == Vec3{});
    CHECK(app.stats().uploads.probe_volumes == 2);
    // Check every pixel of a mirror and a rough receiver against the
    // directional visibility in the volume. Include uncovered pixels and
    // covered receivers with every probe blocked.
    auto metal                 = draws;
    metal[0].material.metallic = 1;
    l.lighting_view            = LightingView::reflected_sky;
    for (const float rough : {.06f, 1.f}) {
        metal[0].material.roughness = rough;
        l.probes.reset();
        HdrImage open;
        CHECK(app.render(camera, metal, {}, l, nullptr, {}, &open));
        CHECK(rgb(open, middle).x > 0);
        l.probes = first;
        CHECK(app.render(camera, metal, {}, l, nullptr, {}, &color));
        for (unsigned y = 0; y < color.height; ++y)
            for (unsigned x = 0; x < color.width; ++x) {
                const auto d =
                    camera_direction(camera, color.width, color.height, x + .5f, y + .5f);
                const Vec3 n{0, 0, 1}, reflected{d.x, d.y, -d.z};
                const auto lobe   = reflected * (1 - rough * rough) + n * (rough * rough);
                const auto sample = first->lookup(d * (-2 / d.z), lobe, n);
                const auto i      = y * color.width + x;
                CHECK(
                    close(rgb(color, i), rgb(open, i) * (1 - sample.light.sky_occlusion), .0015f));
            }
        const auto reflectedSky = rgb(color, middle);
        HdrImage total;
        l.lighting_view = LightingView::reflected_specular;
        CHECK(app.render(camera, metal, {}, l, nullptr, {}, &total));
        if (rough < .1f)
            CHECK(total.rgba == color.rgba);
        else
            CHECK(rgb(total, middle).z > reflectedSky.z + .02f);
        l.lighting_view = LightingView::reflected_sky;
        l.probes        = fixture(true);
        CHECK(app.render(camera, metal, {}, l, nullptr, {}, &color));
        CHECK(rgb(color, middle) == Vec3{} && rgb(color, 0) == rgb(open, 0));
    }
    l.environment = 0;
    l.probes.reset();
    CHECK(capture(LightingView::beauty) && color.rgba == baseline && !inGraph(app));
    l.antialiasing = l.temporal_aa = true;
    CHECK(app.render(camera, draws, {}, l) && !app.inspect_graph().previous_temporal);
    CHECK(app.render(camera, draws, {}, l) && app.inspect_graph().previous_temporal);
    l.probes = first;
    CHECK(app.render(camera, draws, {}, l) && !app.inspect_graph().previous_temporal);
    CHECK(app.render(camera, draws, {}, l) && app.inspect_graph().previous_temporal);
    l.probes = fixture(true);
    CHECK(app.render(camera, draws, {}, l) && !app.inspect_graph().previous_temporal);
    l.lighting_view = LightingView::diffuse_bounce;
    CHECK(app.render(camera, draws, {}, l) && !app.inspect_graph().previous_temporal);
    const auto before = app.stats().submitted;
    CHECK(!capture(LightingView(999)) && app.stats().submitted == before);
    // Three distinct, constant fields make a wrong level index, a hard
    // transition or an invalid normalization visible in the linear image.
    const auto grid = ProbeGrid::around({0, 0, -2}, .16f, {6, 6, 6}, 3);
    std::vector<Probe> data(grid.size());
    constexpr Vec3 channels[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (uint32_t i = 0; i < grid.size(); ++i) {
        data[i].distance.fill({4, 16});
        for (auto& v : data[i].light)
            v.bounce = channels[i / grid.cells_per_level()];
    }
    l              = dark();
    l.antialiasing = false;
    l.probes       = std::make_shared<const ProbeVolume>(grid, std::move(data));
    CHECK(capture(LightingView::diffuse_bounce));
    unsigned nearPixels = 0, farPixels = 0, transition = 0;
    for (unsigned y = 0; y < color.height; ++y)
        for (unsigned x = 0; x < color.width; ++x) {
            const auto d = camera_direction(camera, color.width, color.height, x + .5f, y + .5f);
            const Vec3 p = d * (-2 / d.z), n{0, 0, 1};
            const auto expected = l.probes->lookup(p, n, n).light.bounce * .96f;
            const auto actual   = rgb(color, y * color.width + x);
            CHECK(close(expected, actual, .001f));
            nearPixels += actual.x > .9f;
            farPixels += actual.z > .9f;
            transition += actual.y > .1f && (actual.x > .1f || actual.z > .1f);
        }
    CHECK(nearPixels && farPixels && transition > 500);
    CHECK(capture(LightingView::probe_levels));
    CHECK(close(rgb(color, middle), {.025f, .68f, .36f}, .001f));

    // The arriving column is bright. It must ease into the fade instead
    // of flashing across the receiver at the instant the lattice snaps.
    const auto column = [&](float focus) {
        const auto g = ProbeGrid::around({focus, 0, -2}, .125f, {8, 8, 8}, 2);
        std::vector<Probe> field(g.size());
        for (uint32_t i = 0; i < field.size(); ++i) {
            field[i].distance.fill({4, 16});
            if (i < g.cells_per_level() && g.center(i).x == .625f)
                for (auto& p : field[i].light)
                    p.bounce = white;
        }
        l.probes = std::make_shared<const ProbeVolume>(g, std::move(field));
        return capture(LightingView::diffuse_bounce);
    };
    CHECK(column(.124999f));
    const auto previous = color;
    CHECK(column(.125001f));
    for (size_t i = 0; i < color.rgba.size() / 4; ++i)
        CHECK(close(rgb(previous, i), rgb(color, i), .0001f));
    CHECK(column(.1875f));
    unsigned bright = 0;
    for (size_t i = 0; i < color.rgba.size() / 4; ++i)
        bright += rgb(color, i).x > .02f;
    CHECK(bright > 30);

    // Hold the receiver, camera and world-space gradient still. Scrolling
    // a fractional lattice at large X must leave the common region unchanged.
    constexpr float large = 524288;
    auto shifted          = draws;
    shifted[0].position.x = camera.position.x = large;
    auto gradient                             = [&](float delta, HdrImage& frame) {
        const auto g = ProbeGrid::around({large + delta, 0, -2}, .1f, {12, 8, 6}, 1);
        std::vector<Probe> values(g.size());
        for (uint32_t i = 0; i < values.size(); ++i) {
            values[i].distance.fill({1, 1});
            for (auto& p : values[i].light)
                p.bounce = {1 + (g.center(i).x - large), .5f, 0};
        }
        l.probes        = std::make_shared<const ProbeVolume>(g, std::move(values));
        l.lighting_view = LightingView::diffuse_bounce;
        return app.render(camera, shifted, {}, l, nullptr, {}, &frame);
    };
    HdrImage beforeScroll, afterScroll;
    CHECK(gradient(0, beforeScroll) && gradient(.125f, afterScroll));
    CHECK(rgb(beforeScroll, middle + 5).x > rgb(beforeScroll, middle - 5).x + .05f);
    for (int row = -4; row <= 4; ++row) {
        for (int column = -5; column <= 5; ++column) {
            const auto i = size_t(int(middle) + row * int(color.width) + column);
            CHECK(close(rgb(beforeScroll, i), rgb(afterScroll, i), .001f));
        }
    }

    CHECK(app.release_assets());
    return 0;
}

int styles() {
    Engine app;
    RendererOptions opts;
    opts.frames_in_flight = 1;
    opts.indexed_textures = false;
    CHECK(app.open(128, 96, "Probe styles", sandbox::programs, nullptr, nullptr, opts));
    Scene scene;
    add(scene, -2, 5);
    const auto draws = app.upload_scene(scene);
    CHECK(draws.size() == 1);
    const auto probes = fixture(false);
    PointLight lamp{{0, 0, 0}, {2, 2, 2}, 6};
    for (auto effect : {sandbox::pbr, sandbox::toon, sandbox::zine}) {
        sandbox::Style style;
        style.effect       = effect;
        Lighting light     = style.apply(dark());
        light.antialiasing = false;
        light.light_mode   = LightMode::clustered;
        HdrImage off, direct, on, all, again;
        auto draw = [&](HdrImage& img) {
            return app.render({}, draws, {}, light, nullptr, {}, &img);
        };
        CHECK(draw(off));
        light.points = {&lamp, 1};
        CHECK(draw(direct));
        light.probes = probes;
        CHECK(draw(on));
        light.light_mode = LightMode::all;
        CHECK(draw(all));
        CHECK(on.rgba == all.rgba);
        light.probes.reset();
        CHECK(draw(again) && again.rgba == direct.rgba);
        const auto i = (on.height / 2) * on.width + on.width / 2;
        CHECK(rgb(direct, i).x > rgb(off, i).x && rgb(on, i).x > rgb(direct, i).x);
        for (size_t j = 0; j < on.rgba.size(); ++j) {
            CHECK(std::isfinite(on.rgba[j]));
            // Zine stores ink, layer and depth. Toon stores signed depth.
            if ((effect == sandbox::zine && j % 4 != 0) || j % 4 == 3)
                CHECK(on.rgba[j] == direct.rgba[j]);
        }
        auto panel                 = draws;
        panel[0].material.tint     = {};
        panel[0].material.emissive = {4, 3, 2};
        light.points               = {};
        light.geometry             = GeometryMode::legacy;
        HdrImage glow;
        CHECK(app.render({}, panel, {}, light, nullptr, {}, &glow));
        CHECK(rgb(glow, i).x > .9f);
        if (effect == sandbox::zine) CHECK(glow.rgba[4 * i + 2] == 0 && glow.rgba[4 * i + 3] > 0);
        if (app.stats().gpu_geometry) {
            light.geometry = GeometryMode::gpu;
            HdrImage driven;
            CHECK(app.render({}, panel, {}, light, nullptr, {}, &driven));
            CHECK(driven.rgba == glow.rgba);
        }
    }
    CHECK(app.release_assets());
    return 0;
}
}  // namespace
int main() {
    return parity() || styles();
}
