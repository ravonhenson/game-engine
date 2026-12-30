// Compare actual linear scene pixels, including transparent coverage and
// custom shaders. Positive controls prevent two unlit images from passing.
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

#include "assets/cooked.h"
#include "engine/engine.h"

#define CHECK(...)                                                                  \
    do {                                                                            \
        if (!(__VA_ARGS__))                                                         \
            throw std::runtime_error(std::to_string(__LINE__) + ": " #__VA_ARGS__); \
    } while (false)

namespace {
using namespace engine;

bool ran(const graph::Plan& plan, const char* name) {
    return std::ranges::any_of(plan.steps, [&](const auto& s) { return s.name == name; });
}

void same(const HdrImage& a, const HdrImage& b) {
    CHECK(a.width == b.width && a.height == b.height && !a.rgba.empty() &&
          a.rgba.size() == b.rgba.size());
    for (size_t i = 0; i < a.rgba.size(); ++i) {
        const auto error = std::abs(a.rgba[i] - b.rgba[i]);
        if (!(error <= .001f)) {
            std::cerr << "HDR pixel " << (i / 4) % a.width << "," << (i / 4) / a.width
                      << " channel " << (i % 4) << " clustered " << a.rgba[i] << " reference "
                      << b.rgba[i] << "\n";
            CHECK(false);
        }
    }
}

float pixel(const HdrImage& image, unsigned x, unsigned y, unsigned channel) {
    return image.rgba.at((y * image.width + x) * 4 + channel);
}

struct Test {
    Engine app;
    Camera camera{{}, 0, 0, .25f, 64, 1};
    Lighting lighting{
        .sun_radiance = {}, .environment = 0, .shadows = false, .antialiasing = false};
    PointLight primary{};
    InstanceScene instances;
    Mesh quad;
    Material white;
    profile::ClusterStats stats{};
    HdrImage result;
    uint32_t w{}, h{};

    explicit Test(uint32_t slots) {
        const std::array effects{EffectProgram{CLUSTER_SHADER, {}}};
        CHECK(app.open(321, 201, "Clustered linear HDR", effects, nullptr, nullptr,
                       {.frames_in_flight = slots}));
        CHECK(app.enable_profiling(profile::Detail::graph));
        Input input;
        CHECK(app.poll(input));
        w                              = app.stats().width;
        h                              = app.stats().height;
        const SurfaceVertex vertices[] = {{{-1, -1, 0}, {0, 0, 1}, 0, 1},
                                          {{1, -1, 0}, {0, 0, 1}, 1, 1},
                                          {{1, 1, 0}, {0, 0, 1}, 1, 0},
                                          {{-1, 1, 0}, {0, 0, 1}, 0, 0}};
        constexpr uint32_t indices[]   = {0, 1, 2, 0, 2, 3};
        CHECK(app.set_mesh(quad, vertices, indices));
        white.texture = app.white_texture();
        CHECK(white.texture.id);
    }

    Draw panel(float distance) const {
        return {quad, white, {0, 0, -distance}, {distance * 2, distance * 1.1f, 1}};
    }
    float center(unsigned c = 0) const { return pixel(result, w / 2, h / 2, c); }

    void render(std::span<const Draw> draws, LightMode mode, HdrImage& image) {
        lighting.light_mode = mode;
        CHECK(app.render(camera, draws, primary, lighting, nullptr, instances, &image));
        CHECK(image.width == w && image.height == h);
        const auto graph = app.inspect_graph();
        CHECK(ran(graph.plan, "HDR capture"));
        std::vector<profile::Frame> tail;
        CHECK(app.drain_profiles(tail) && tail.size() == 1 &&
              tail[0].completed_submission == graph.submission);
        const auto& counters = tail[0].previous_clusters;
        const bool clustered = ran(graph.plan, "Light assignment");
        CHECK(clustered == ran(graph.plan, "Depth pyramid") && clustered == bool(counters));
        CHECK(tail[0].previous_passes.size() == graph.plan.steps.size());
        if (mode == LightMode::all) CHECK(!clustered);
        if (mode == LightMode::clustered) CHECK(clustered);
        if (clustered) {
            CHECK(ran(graph.plan, "Depth prepass") && ran(graph.plan, "Cluster stats"));
            CHECK(counters->tiles_x == (w + 31) / 32 && counters->tiles_y == (h + 31) / 32);
            CHECK(counters->lights == lighting.points.size() + lighting.spots.size());
            CHECK(counters->slices == 24 && counters->list_bytes && counters->pyramid_bytes &&
                  counters->readback_bytes);
            stats = *counters;
        }
    }

    void compare(std::span<const Draw> draws, bool forward = false) {
        HdrImage reference;
        render(draws, LightMode::clustered, result);
        render(draws, LightMode::all, reference);
        same(result, reference);
        if (forward) {
            render(draws, LightMode::automatic, reference);
            CHECK(!ran(app.inspect_graph().plan, "Depth prepass"));
            same(result, reference);
        }
    }
};

void basics(Test& t) {
    auto plane = t.panel(4);
    const std::span scene{&plane, 1u};
    t.compare(scene, true);
    CHECK(t.center() == 0 && t.center(3) == 1 && !t.stats.occupied);
    // The entire viewport ends exactly on slice boundary 12, including the
    // narrow partial tiles. Depth can remove only the following 11 slices.
    const auto tiles = t.stats.tiles_x * t.stats.tiles_y;
    CHECK(t.stats.active == tiles * 13);
    PointLight point{{0, 0, -3}, {12, 0, 0}, 1.5f, {1}};
    t.primary = point;
    t.compare(scene, true);
    const float softened = t.center();
    CHECK(softened > 0 && !t.stats.occupied);
    t.primary.radius = 2;
    t.compare(scene, true);
    CHECK(t.center() > .39f * softened && t.center() < .41f * softened);
    t.primary         = {};
    t.lighting.points = {&point, 1};
    t.compare(scene, true);
    CHECK(std::abs(t.center() - 2.f * softened) < .005f);
    CHECK(t.center() > 1 && t.center(1) == 0 && t.stats.occupied > 0 &&
          t.stats.occupied < t.stats.active);
    CHECK(pixel(t.result, 0, 0, 0) == 0);
    point.range = .99f;
    t.compare(scene, true);
    CHECK(t.center() == 0);
    point.range = 0;
    t.compare(scene, true);
    CHECK(t.center() > 1 && pixel(t.result, 0, 0, 0) > 0 && t.stats.unbounded == 1);
    CHECK(t.stats.occupied == t.stats.active && t.stats.references == t.stats.active);

    SpotLight spot{{0, 0, -2}, {0, 24, 0}, 3, {0, 0, -3}, .2f, .4f, {2}};
    t.lighting.spots = {&spot, 1};
    t.compare(scene, true);
    CHECK(t.center() > 1 && t.center(1) > 1 && t.stats.maximum == 2);
    CHECK(pixel(t.result, t.w * 3 / 4, t.h / 2, 1) == 0);
    const auto edge = pixel(t.result, t.w / 2 + unsigned(.075 * t.h), t.h / 2, 1);
    CHECK(edge > 0 && edge < t.center(1));
    spot.direction.z = 1;
    t.compare(scene, true);
    CHECK(t.center(1) == 0 && t.center() > 1);
    spot.direction.z = -1;
    spot.range       = 0;
    t.compare(scene, true);
    CHECK(t.stats.unbounded == 2 && t.center(1) > 1);
    const auto before = t.app.stats().submitted;
    spot.outer_angle  = spot.inner_angle;
    CHECK(!t.app.render(t.camera, scene, {}, t.lighting));
    spot.outer_angle = .6f;
    spot.direction   = {};
    CHECK(!t.app.render(t.camera, scene, {}, t.lighting));
    spot.direction = {0, 0, -1};
    point.range    = std::numeric_limits<float>::infinity();
    CHECK(!t.app.render(t.camera, scene, {}, t.lighting) && before == t.app.stats().submitted);
    t.lighting.points     = {};
    t.lighting.spots      = {};
    t.lighting.light_mode = static_cast<LightMode>(999);
    CHECK(!t.app.render(t.camera, scene, {}, t.lighting) && before == t.app.stats().submitted);
    t.lighting.light_mode = LightMode::automatic;
}

void boundaries(Test& t) {
    // A small sphere centered just across each 32-pixel tile edge must still
    // reach both adjacent pixels. Check both sides of a logarithmic split.
    std::vector<PointLight> points;
    for (uint32_t x = 32; x < t.w; x += 32) {
        const float wx = (float(x) - t.w * .5f) * 8.f / t.h;
        points.push_back({{wx, 0, -3.97f}, {.02f, .005f, .002f}, .09f});
    }
    for (uint32_t y = 32; y < t.h; y += 32) {
        const float wy = (t.h * .5f - float(y)) * 8.f / t.h;
        points.push_back({{0, wy, -3.97f}, {.02f, .005f, .002f}, .09f});
    }
    t.lighting.points = points;
    for (float d : {3.9999f, 4.f, 4.0001f}) {
        const auto plane = t.panel(d);
        t.compare({&plane, 1});
        CHECK(!t.stats.overflow && t.stats.maximum < points.size());
        for (uint32_t x = 32; x < t.w; x += 32)
            CHECK(pixel(t.result, x - 1, t.h / 2, 0) > .05f &&
                  pixel(t.result, x, t.h / 2, 0) > .05f);
        for (uint32_t y = 32; y < t.h; y += 32)
            CHECK(pixel(t.result, t.w / 2, y - 1, 0) > .05f &&
                  pixel(t.result, t.w / 2, y, 0) > .05f);
    }
    t.lighting.points = {};
}

void coverage(Test& t) {
    // The left half of this mask covers a transparent green sheet. The right
    // half is a hole. A second, red sheet sits in front of the entire mask.
    std::filesystem::create_directories(FIXTURE_DIR);
    constexpr auto path = FIXTURE_DIR "/mask.etex";
    std::vector<uint8_t> pixels(32 * 32 * 4, 255);
    for (unsigned i = 0; i < 32 * 32; ++i)
        if (i % 32 >= 16) pixels[4 * i + 3] = 0;
    std::string error;
    CHECK(assets::write_cooked(
        path, assets::prepare_texture(32, 32, assets::TextureUse::color, pixels, false), error));
    auto mask             = t.panel(4);
    mask.material.texture = t.app.load_texture(path);
    mask.material.alpha   = {AlphaMode::mask, 1, .5f};
    mask.material.tint    = {0, 0, 1};
    mask.material.unlit   = true;
    auto front = t.panel(2), rear = t.panel(7);
    front.material.alpha = rear.material.alpha = {AlphaMode::blend, .5f};
    std::array lights{PointLight{{0, 0, -1.4f}, {4, 0, 0}, 1.6f},
                      PointLight{{0, 0, -6.4f}, {0, 12, 0}, 2.5f}};
    t.lighting.points = lights;
    std::array layers{rear, mask, front};
    t.compare(layers, true);
    const auto x = t.w / 2 - t.w / 20, y = t.h / 2;
    auto left  = [&](unsigned c) { return pixel(t.result, x, y, c); };
    auto right = [&](unsigned c) { return pixel(t.result, t.w - x - 1, y, c); };
    CHECK(left(0) > .1f && left(1) == 0 && left(2) > .45f && left(3) == 1);
    CHECK(right(0) > .1f && right(1) > .05f && right(2) == 0 && std::abs(right(3) - .75f) < .002f);
    CHECK(t.stats.active > t.stats.tiles_x * t.stats.tiles_y * 13);
    const auto ordered = t.result;
    std::reverse(layers.begin(), layers.end());
    t.compare(layers, true);
    same(t.result, ordered);

    // A second repeat reverses which side of the center has coverage.
    layers[1].material.tiling = 2;
    t.compare(layers, true);
    CHECK(left(1) > .05f && left(2) == 0 && right(1) == 0 && right(2) > .45f);

    // Vertex opacity is interpolated across a separately imported mesh.
    // The material factor places the cutoff at the middle of the viewport.
    assets::Model model;
    model.nodes.push_back({.count = 1});
    auto& g                = model.primitives.emplace_back().geometry;
    g.vertices             = {{{-1, -1, 0}, {0, 0, 1}},
                              {{1, -1, 0}, {0, 0, 1}},
                              {{1, 1, 0}, {0, 0, 1}},
                              {{-1, 1, 0}, {0, 0, 1}}};
    g.vertices[1].color[3] = g.vertices[2].color[3] = 0;
    g.indices                                       = {0, 1, 2, 0, 2, 3};
    constexpr auto faded                            = FIXTURE_DIR "/vertex-mask.emodel";
    CHECK(assets::write_cooked(faded, model, error));
    const auto imported = t.app.load_model(faded);
    CHECK(imported.size() == 1 && imported.front().material.vertex_colors);
    auto& gradient                  = layers[1];
    gradient.mesh                   = imported.front().mesh;
    gradient.material.texture       = t.white.texture;
    gradient.material.vertex_colors = true;
    gradient.material.alpha         = {AlphaMode::mask, .8f, .4f};
    t.compare(layers, true);
    CHECK(left(1) == 0 && left(2) > .45f && right(1) > .05f && right(2) == 0);
    gradient.material.alpha.factor = .3f;
    t.compare(layers, true);
    CHECK(left(1) > .05f && left(2) == 0 && right(1) > .05f && right(2) == 0);
    t.lighting.points = {};
}

void tiedDepth(Test& t) {
    // The prepass must preserve the first strict LESS winner on a depth tie.
    auto front           = t.panel(4);
    front.material.unlit = true;
    front.material.tint  = {1, 0, 0};
    auto other           = front;
    other.material.tint  = {0, 1, 0};
    std::array layers{front, other};
    t.compare(layers, true);
    CHECK(t.center(0) == 1 && t.center(1) == 0);
    std::reverse(layers.begin(), layers.end());
    t.compare(layers, true);
    CHECK(t.center(0) == 0 && t.center(1) == 1);
    const auto far = t.panel(t.camera.farthest);
    t.compare({&far, 1}, true);
    CHECK(t.center(3) == 0);
}

void capacity(Test& t) {
    auto plane = t.panel(4);
    std::vector<PointLight> points(1025, {{0, 0, -3}, {}, 2});
    // Only the last entry illuminates the object. A truncated list produces black.
    points.back().intensity = {0, 0, 10};
    t.lighting.points       = points;
    t.compare({&plane, 1});
    CHECK(t.stats.overflow > 0 && t.stats.maximum == 1025 && t.stats.group_capacity == 32 &&
          t.center(2) > 1);
    t.render({&plane, 1}, LightMode::automatic, t.result);
    CHECK(ran(t.app.inspect_graph().plan, "Light assignment") && t.center(2) > 1);
    // Sparse higher indices must fit even beyond the dense capacity.
    for (size_t i = 0; i + 1 < points.size(); ++i)
        points[i].position.x = 500;
    t.compare({&plane, 1});
    CHECK(!t.stats.overflow && t.stats.maximum == 1 && t.center(2) > 1);
    for (auto& light : points)
        light.position.x = 0;
    std::rotate(points.begin(), points.end() - 1, points.end());
    t.lighting.points = {points.data(), 1024};
    t.compare({&plane, 1});
    CHECK(!t.stats.overflow && t.stats.maximum == 1024 && t.center(2) > 1);
    // Only finite ranges count toward automatic selection. Unused model
    // metadata must not be dereferenced for an empty instance population.
    InstanceModel unused;
    unused.near_mesh.material.effect = {999};
    t.instances.models               = {&unused, 1};
    t.lighting.points                = {points.data(), 32};
    t.render({&plane, 1}, LightMode::automatic, t.result);
    CHECK(ran(t.app.inspect_graph().plan, "Light assignment") && t.center(2) > 1);
    points[31].range = 0;
    t.render({&plane, 1}, LightMode::automatic, t.result);
    CHECK(!ran(t.app.inspect_graph().plan, "Depth prepass") && t.center(2) > 1);
    points[31].range  = 2;
    t.instances       = {};
    t.lighting.points = {points.data(), 64};

    // Arbitrary discard in a user surface cannot be guessed by the prepass.
    // The exposed fragment list must really exclude the offscreen lights.
    plane.material.effect = EffectId{1};
    for (auto& l : points)
        l.position.x = 500;
    points.front() = {{0, 0, -3}, {1, 0, 0}, 3, {0x80000002u}};
    SpotLight spot{{0, 0, -2}, {0, 3, 0}, 0, {0, 0, -1}, .35f, .8f, {5}};
    t.lighting.spots          = {&spot, 1};
    auto background           = t.panel(8);
    background.material.tint  = {0, 0, 1};
    background.material.unlit = true;
    std::array mixed{plane, background};
    t.compare(mixed);
    CHECK(pixel(t.result, t.w / 4, t.h / 2, 2) == 1);
    CHECK(pixel(t.result, t.w / 2 + t.w / 20, t.h / 2, 0) > 0 &&
          pixel(t.result, t.w / 2 + t.w / 20, t.h / 2, 1) > 0);
    t.lighting.parameters[0][0] = 1;
    t.render(mixed, LightMode::clustered, t.result);
    CHECK(pixel(t.result, t.w / 2 + t.w / 20, t.h / 2, 0) == 2 &&
          pixel(t.result, t.w / 2 + t.w / 20, t.h / 2, 1) == 65);
    auto graph = t.app.inspect_graph();
    CHECK(graph.plan.transients.size() == 2);
    t.lighting.parameters = {};
    t.lighting.points     = {};
    t.lighting.spots      = {};
}

void animated(Test& t) {
    const auto saved = t.camera;
    std::vector<PointLight> points(180);
    std::vector<SpotLight> spots(57);
    t.lighting.points    = points;
    t.lighting.spots     = spots;
    auto plane           = t.panel(5);
    auto layer           = t.panel(3);
    layer.material.alpha = {AlphaMode::blend, .45f};
    std::array surfaces{layer, plane};
    for (int frame = 0; frame < 8; ++frame) {
        const float phase     = frame * .61f;
        t.camera.position     = {.3f * std::cos(phase), .2f * std::sin(phase), .5f};
        t.camera.yaw          = .35f * std::sin(phase);
        t.camera.pitch        = .34f * std::cos(phase);
        t.camera.focal_length = 1.f + .14f * frame;
        for (unsigned i = 0; i < points.size(); ++i) {
            points[i] = {{6.f * std::sin(phase + i * .1f), 4.f * std::cos(phase * .6f + i * .71f),
                          -float(i % 16) * .4f},
                         {.1f, .03f, .2f},
                         i == 0 ? 0.f : .3f + .4f * (i % 4),
                         {i + 1}};
        }
        for (unsigned i = 0; i < spots.size(); ++i) {
            spots[i] = {{4.f * std::cos(phase + i), 3.f * std::sin(phase + i * .81f), -2},
                        {.2f, .3f, .04f},
                        i ? 4.f : 0.f,
                        {std::cos(phase + i), .2f, -1},
                        .1f,
                        i % 2 ? .25f : 1.4f,
                        {500 + i}};
        }
        t.compare(surfaces);
        CHECK(t.stats.unbounded == 2 && t.stats.occupied &&
              t.stats.maximum < points.size() + spots.size());
    }
    t.camera          = saved;
    t.lighting.points = {};
    t.lighting.spots  = {};
}

void skinned(Test& t) {
    const Draw actor{t.app.load_mesh(ASSET_DIR "battlefield/footman.gltf"), t.white, {}};
    const InstanceModel model{actor, actor, 1, 1.28f, 20};
    std::array units{Instance{{-.75f, 0, 0}}, Instance{{.75f, 0, 0}}};
    std::vector<Mat4> pose(10, model_matrix({}, {1, 1, 1}, 0));
    PointLight point{{0, 1, 2}, {6, 3, 2}, 5};
    t.lighting.points = {&point, 1};
    t.camera.position = {0, 1, 5};
    for (auto mode : {Submission::Individual, Submission::Instanced, Submission::Indirect,
                      Submission::GpuCull, Submission::GpuOcclusion}) {
        pose[1][12] += .05f;
        t.instances = {{&model, 1}, units, pose, 10, mode};
        t.compare({}, true);
        CHECK(std::ranges::count_if(t.result.rgba, [](float x) { return x > 0; }) > 500);
    }
    t.camera.position = {};
    t.instances       = {};
    t.lighting.points = {};
}

void asynchronous(Test& t) {
    auto plane = t.panel(4);
    std::vector<PointLight> points(4097, {{500, 0, 0}, {1, 1, 1}, .5f});
    std::vector<size_t> sizes{1, 0, 20, 73, 0, 4097, 40, 2, 256, 0, 16};
    const auto start = t.app.stats().submitted;
    size_t received  = 0;
    auto collect     = [&](const profile::Frame& f) {
        if (!f.completed_submission) return;
        CHECK(f.completed_submission == start + received + 1);
        const auto n = sizes.at(received++);
        CHECK(bool(f.previous_clusters) == bool(n));
        if (n) CHECK(f.previous_clusters->lights == n && !f.previous_clusters->occupied);
    };
    for (auto n : sizes) {
        t.lighting.points     = {points.data(), n};
        t.lighting.light_mode = n ? LightMode::clustered : LightMode::automatic;
        CHECK(t.app.render(t.camera, {&plane, 1}, {}, t.lighting));
        collect(t.app.stats().frame);
    }
    CHECK(t.app.release_assets());
    std::vector<profile::Frame> tail;
    CHECK(t.app.drain_profiles(tail));
    for (const auto& f : tail)
        collect(f);
    CHECK(received == sizes.size() && t.app.drain_profiles(tail) && tail.empty());
}

}  // namespace

int main() try {
    for (auto slots : {1u, 2u}) {
        Test t(slots);
        basics(t);
        boundaries(t);
        coverage(t);
        tiedDepth(t);
        capacity(t);
        animated(t);
        skinned(t);
        asynchronous(t);
        std::cout << "Clustered HDR, visibility, overflow and slot checks passed with " << slots
                  << " slot(s)\n";
    }
} catch (const std::exception& e) {
    std::cerr << "Cluster checks failed at " << e.what() << "\n";
    return 1;
}
