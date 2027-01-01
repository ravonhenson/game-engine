#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

#include "engine/engine.h"
#include "vulkan/state.h"

#define CHECK(...)                                                                               \
    do {                                                                                         \
        if (!(__VA_ARGS__)) {                                                                    \
            std::cerr << "Temporal check failed at " << __LINE__ << " " << #__VA_ARGS__ << "\n"; \
            return 1;                                                                            \
        }                                                                                        \
    } while (false)

namespace {
using namespace engine;
using enum TemporalRejection;
const EffectProgram history{.resolve = HISTORY_SHADER, .history = true};
constexpr float code(TemporalRejection reason) {
    return -float(reason);
}
constexpr uint32_t indices[] = {0, 1, 2, 0, 2, 3};
using Quad                   = std::array<SurfaceVertex, 4>;
Quad quad(float x = 0, float z = 0) {
    return {{{{x - .52f, -.65f, z}, {0, 0, 1}},
             {{x + .52f, -.65f, z}, {0, 0, 1}},
             {{x + .52f, .65f, z}, {0, 0, 1}},
             {{x - .52f, .65f, z}, {0, 0, 1}}}};
}
Mat4 translate(float x, float y = 0) {
    return model_matrix({x, y, 0}, {1, 1, 1}, 0);
}

struct Fixture {
    Engine app;
    Lighting light;
    Camera eye{{0, 0, 4}, 0, 0, .05f, 120, 2};
    TemporalImage data;
    Input input;
    graph::Inspection info;
    Mesh mesh;
    float unit{};
    int init(uint32_t slots) {
        CHECK(app.open(320, 200, "Temporal reprojection", {&history, 1}, nullptr, nullptr,
                       {.frames_in_flight = slots}));
        light.shadows     = false;
        light.temporal_aa = true;
        light.light_mode  = LightMode::clustered;
        unit              = app.stats().height * .25f;
        CHECK(unit > 0 && app.set_mesh(mesh, quad(), indices));
        return 0;
    }
    Draw item(uint32_t id, float x = 0, Vec3 tint = {1, 0, 0}) {
        Draw d{mesh, {app.white_texture(), tint}, {x, 0, 0}};
        d.object_id      = {id};
        d.material.unlit = true;
        return d;
    }
    bool draw(std::span<const Draw> draws = {}, const InstanceScene& scene = {},
              HdrImage* linear = nullptr) {
        if (!app.poll(input) || !app.render(eye, draws, {}, light, nullptr, scene, linear, &data))
            return false;
        info        = app.inspect_graph();
        auto finite = [](const HdrImage& im) {
            return im.width && im.height && im.rgba.size() == size_t(im.width) * im.height * 4 &&
                   std::ranges::all_of(im.rgba, [](float f) { return std::isfinite(f); });
        };
        return finite(data.motion) && finite(data.result) &&
               data.motion.width == info.render_width && data.motion.height == info.render_height &&
               data.result.width == app.stats().width && data.result.height == app.stats().height;
    }
    // x in world units on the z=0 plane. Tests sample the centers of broad surfaces.
    float channel(const HdrImage& im, float x, unsigned c) const {
        const auto column = uint32_t(im.width * .5f + x * im.height * .25f);
        return im.rgba.at(4 * (size_t(im.height / 2) * im.width + column) + c);
    }
    float weight(float x = 0) const { return channel(data.result, x, 3); }
    bool velocity(float x, float dx, float dy = 0) const {
        const float mx = channel(data.motion, x, 0), my = channel(data.motion, x, 1);
        if (std::abs(mx - dx) < .035f && std::abs(my - dy) < .035f) return true;
        std::cerr << "Expected motion (" << dx << "," << dy << ") at " << x << ", got (" << mx
                  << "," << my << ")\n";
        return false;
    }
};

// A stationary alpha-tested edge covers the center pixel on only some
// jitter phases. Its two layers must converge without losing either
// contribution, or keeping a stale image through an edit.
int stationary(Fixture& f) {
    const auto original       = f.light;
    auto& light               = f.light;
    auto foreground           = f.item(710, .5f / f.unit - .52f);
    foreground.material.alpha = {AlphaMode::mask, 1, .6f};
    auto background           = f.item(711, 0, {0, 1, 0});
    background.scale.x        = 5;
    background.position.z     = -1;
    std::array draws{foreground, background};
    auto& front = draws[0];
    f.app.reset_history();
    std::vector<float> settled;
    float nearest = 10, farthest = -10;
    for (unsigned i = 0; i < 40; i++) {
        CHECK(f.draw(draws));
        if (i < 24) continue;
        auto z   = f.channel(f.data.motion, 0, 3);
        nearest  = std::min(nearest, z);
        farthest = std::max(farthest, z);
        if (settled.empty()) settled = f.data.result.rgba;
        CHECK(f.data.result.rgba == settled);
    }
    CHECK(farthest - nearest > .2f);
    CHECK(f.channel(f.data.result, 0, 0) > .18f && f.channel(f.data.result, 0, 1) > .18f);
    CHECK(f.channel(f.data.result, -.25f, 0) > .7f);
    // Recolor an already settled half-covered pixel across consecutive
    // jitter phases. The previous tint must not survive in the next view.
    for (unsigned i = 0; i < 2; ++i) {
        front.material.tint = i == 0 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
        for (unsigned j = 0; j < 25; ++j)
            CHECK(f.draw(draws));
        const float stale = f.channel(f.data.result, 0, i == 0 ? 0 : 2);
        std::cout << "Settled old tint " << stale << "\n";
        CHECK(stale < .002f);
    }
    // Changing the cutoff reveals the green surface under the mask. A
    // stable object ID alone must not authorize a cross-surface match.
    front.material.alpha.cutoff = 1.1f;
    CHECK(f.draw(draws) && f.weight(-.25f) == code(surface));
    CHECK(f.channel(f.data.result, -.25f, 0) < .001f && f.channel(f.data.result, -.25f, 1) > .7f);
    front.material.alpha.cutoff = .5f;
    CHECK(f.draw(draws) && f.channel(f.data.result, -.25f, 0) > .7f);
    front.material.alpha.factor = .25f;
    CHECK(f.draw(draws) && f.channel(f.data.result, -.25f, 1) > .7f);
    front.material.alpha.factor = 1;
    CHECK(f.draw(draws) && f.draw(draws));
    front.material.tint = {0, 0, 1};
    CHECK(f.draw(draws) && f.channel(f.data.result, -.25f, 2) > .7f);
    light.exposure = 0;
    CHECK(f.draw(draws) && f.channel(f.data.result, -.25f, 2) < .001f);
    light                = original;
    light.environment    = 0;
    light.sun_radiance   = {};
    front.material.unlit = false;
    front.material.tint  = {1, 1, 1};
    PointLight lamp{{-.25f, 0, 1}, {3, 0, 0}};
    light.points = {&lamp, 1};
    for (unsigned i = 0; i < 25; i++)
        CHECK(f.draw(draws));
    CHECK(f.weight(-.25f) == 1 && f.channel(f.data.result, -.25f, 0) > .6f);
    // Keep the span and light ID unchanged. Only its contents change.
    lamp.intensity = {0, 0, 3};
    CHECK(f.draw(draws) && f.channel(f.data.result, -.25f, 2) > .6f);
    CHECK(f.channel(f.data.result, -.25f, 0) < .001f);

    // Glass over a distant surface has no shared motion vector. The
    // stationary composite can settle, but moving or removing the pane
    // must reveal the background without retaining its old blue color.
    light                = original;
    auto glass           = f.item(712, 0, {0, 0, 1});
    glass.material.alpha = {AlphaMode::blend, .5f};
    std::array panes{background, glass};
    for (unsigned i = 0; i < 25; i++)
        CHECK(f.draw(panes));
    CHECK(f.weight() == 1 && f.channel(f.data.result, 0, 2) > .2f &&
          f.channel(f.data.result, 0, 1) > .2f);
    panes[1].position.x += .125f;
    CHECK(f.draw(panes) && f.weight() == code(reactive));
    for (unsigned i = 0; i < 24; i++)
        CHECK(f.draw(panes));
    CHECK(f.weight() == 1);
    CHECK(f.draw(std::span(panes).first(1)) && f.weight() == code(surface));
    CHECK(f.channel(f.data.result, 0, 2) < .001f && f.channel(f.data.result, 0, 1) > .7f);
    f.app.reset_history();
    return 0;
}

// Strafe past a bright edge in front of a more distant wall. A thin
// contribution to a wall pixel must not follow the wall after the
// foreground has moved on. Look outside the reconstruction footprint.
int trailingEdge(Fixture& f) {
    auto front      = f.item(730);
    auto wall       = f.item(731, 0, {0, 1, 0});
    wall.position.z = -3;
    wall.scale      = {12, 4, 1};
    std::array draws{front, wall};
    const auto start = f.eye;
    float peak       = 0;
    for (float direction : {-1.f, 1.f}) {
        f.app.reset_history();
        const float step = direction * 9.25f / f.unit;
        f.eye.position.x = -6 * step;
        for (unsigned i = 0; i < 32; ++i)
            CHECK(f.draw(draws));
        for (int i = 1; i <= 12; ++i) {
            f.eye.position.x = (i - 6) * step;
            CHECK(f.draw(draws));
            const float edge = direction * .52f - f.eye.position.x;
            CHECK(f.channel(f.data.result, edge - direction * 4 / f.unit, 0) > .7f);
            for (int x = 3; x <= 27; ++x) {
                float p = edge + direction * x / f.unit;
                peak    = std::max(peak, f.channel(f.data.result, p, 0));
            }
        }
    }
    std::cout << "Bright edge left on distant wall " << peak << "\n";
    CHECK(peak < .002f);
    f.eye = start;
    f.app.reset_history();
    return 0;
}

// Both an entirely missed slat and a clipped object produce a sky
// sample. Keep the former when all taps are safely inside the frustum.
int distantCoverage(Fixture& f) {
    const auto start = f.eye;
    f.eye.farthest   = 4.3f;
    auto slat        = f.item(736, .5f / f.unit);
    slat.scale.x     = .4f / f.unit;
    std::array draws{slat};
    f.app.reset_history();
    unsigned covered = 0, rejected = 0;
    for (int n = 0; n < 24; ++n) {
        // Keep the projected point in the same output pixel while
        // jitter alternates between the bright slat and the background.
        f.eye.yaw = (n % 2 ? .05f : -.05f) / (4 * f.unit);
        CHECK(f.draw(draws));
        covered += f.channel(f.data.motion, 0, 3) > 1;
        if (n && f.weight() < 0) ++rejected;
    }
    std::cout << "Distant slat sampled " << covered << "/24, rejected " << rejected << "\n";
    CHECK(covered && covered < 24 && rejected == 0);
    // Backing away through the far plane must expose clean sky in the
    // center, where even a substantial translation has little parallax.
    f.eye.yaw = 0;
    draws[0]  = f.item(737);
    for (float farPlane : {4.02f, 4.3f}) {
        f.app.reset_history();
        f.eye.position.z = 4;
        f.eye.farthest   = farPlane;
        CHECK(f.draw(draws) && f.draw(draws) && f.weight() > 0);
        f.eye.position.z = farPlane + .02f;
        CHECK(f.draw(draws) && f.info.previous_temporal && f.weight() == code(surface));
        CHECK(f.channel(f.data.motion, 0, 3) == 0);
    }
    f.eye = start;
    f.app.reset_history();
    return 0;
}

// Depth alone cannot decide whether glass and the wall behind it have
// the same screen motion. Exercise the same rigid pane over wall and sky.
int glassMotion(Fixture& f) {
    const auto start    = f.eye;
    auto pane           = f.item(750, 0, {0, 0, 1});
    pane.material.alpha = {AlphaMode::blend, .5f};
    auto wall           = f.item(751, 0, {0, 1, 0});
    wall.position.z     = -4;
    wall.scale          = {4, 4, 1};
    std::array layers{pane, wall};
    for (size_t count : {1u, 2u}) {
        f.eye = start;
        f.app.reset_history();
        auto draws = std::span(layers).first(count);
        for (int i = 0; i < 6; ++i) {
            f.eye.yaw += .004f;
            CHECK(f.draw(draws));
            if (i >= 2) CHECK(f.weight() > .3f);
        }
        // A tenth-pixel step keeps both layers together. A two-pixel
        // step separates them by a pixel or more.
        f.eye.position.x += .1f / f.unit;
        CHECK(f.draw(draws) && f.weight() > .25f);
        f.eye.position.x += 2.f / f.unit;
        CHECK(f.draw(draws) && f.weight() == code(reactive));
    }
    f.eye = start;
    f.app.reset_history();
    return 0;
}

// Check the offline grid against an analytic half-covered pixel, then
// move the camera and switch modes. Neither transition can inherit a
// partial average or interpret the 64-sample index as an interactive phase.
int referenceGrid(Fixture& f) {
    constexpr auto grid   = temporal_reference_grid;
    const auto start      = f.eye;
    const auto original   = f.light;
    auto foreground       = f.item(740, .5f / f.unit - .52f);
    auto background       = f.item(741, 0, {0, 1, 0});
    background.position.z = -1;
    background.scale.x    = 5;
    std::array draws{foreground, background};
    CHECK(f.draw(draws));
    f.light.temporal_view = TemporalView::reference;
    f.light.render_scale  = .75f;
    CHECK(!f.app.render(f.eye, draws, {}, f.light));
    f.light.render_scale = 1;
    auto first           = [&] {
        const float offset = .5f / grid - .5f;
        return !f.info.previous_temporal && f.info.jitter_x == offset && f.info.jitter_y == offset;
    };
    for (uint32_t i = 0; i < grid * grid; ++i) {
        CHECK(f.draw(draws));
        CHECK(i ? f.info.previous_temporal == f.info.submission - 1 : first());
        CHECK(f.info.jitter_x == (i % grid + .5f) / grid - .5f);
        CHECK(f.info.jitter_y == (i / grid + .5f) / grid - .5f);
    }
    const auto& im = f.data.result;
    CHECK(std::abs(f.channel(im, 0, 0) - .5f * f.channel(im, -.25f, 0)) < .005f);
    CHECK(std::abs(f.channel(im, 0, 1) - .5f * f.channel(im, .25f, 1)) < .005f);
    CHECK(f.channel(im, 0, 0) > .38f && f.channel(im, 0, 1) > .38f);
    CHECK(f.draw(draws) && first());
    CHECK(f.draw(draws) && f.info.previous_temporal);
    f.eye.position.x += .1f;
    CHECK(f.draw(draws) && first());
    CHECK(f.draw(draws) && f.info.previous_temporal);
    f.light = original;
    CHECK(f.draw(draws) && !f.info.previous_temporal && f.weight() == code(cold));
    f.eye = start;
    f.app.reset_history();
    return 0;
}

int rigid(Fixture& f) {
    auto& app   = f.app;
    auto& light = f.light;
    auto& eye   = f.eye;
    std::array draws{f.item(11, -1), f.item(12, 1, {0, 1, 0})};
    CHECK(f.draw(draws));
    CHECK(!f.info.previous_temporal && !f.info.jitter_x && !f.info.jitter_y);
    CHECK(f.weight(-1) == code(cold) && f.velocity(-1, 0));
    CHECK(f.info.history_images == 2 && f.info.history_bytes);
    const auto previous = app.stats().submitted;
    light.render_scale  = 0;
    CHECK(!app.render(eye, draws, {}, light));
    light.render_scale = 1;
    light.temporal_aa  = false;
    CHECK(!app.render(eye, draws, {}, light, nullptr, {}, nullptr, &f.data));
    light.temporal_view = TemporalView::motion;
    CHECK(!app.render(eye, draws, {}, light));
    light.temporal_view = TemporalView::color;
    light.temporal_aa   = true;
    const Vec3 one{};
    draws[0].motion.previous_positions = {&one, 1};
    CHECK(!app.render(eye, draws, {}, light));
    draws[0].motion = {};
    CHECK(app.stats().submitted == previous);

    float dx = 0, dy = 0;
    for (int i = 0; i < 8; ++i) {
        std::ranges::reverse(draws);
        CHECK(f.draw(draws));
        CHECK(f.info.previous_temporal + 1 == f.info.submission && f.info.history_images == 4);
        CHECK(f.velocity(-1, 0) && f.velocity(1, 0) && f.velocity(0, 0));
        CHECK(f.weight(-1) > .8f && f.weight(1) > .8f);
        CHECK(std::abs(f.info.jitter_x) < .5f && std::abs(f.info.jitter_y) < .5f);
        dx += f.info.jitter_x;
        dy += f.info.jitter_y;
    }
    CHECK(std::abs(dx) + std::abs(dy) < 1e-5f);
    // A changed object and a moving camera contribute independently.
    draws[0].position.x += .25f;
    draws[1].world_matrix = translate(1.125f, .125f);
    eye.position.x += .0625f;
    std::ranges::reverse(draws);
    CHECK(f.draw(draws));
    CHECK(f.velocity(-.81f, .1875f * f.unit) && f.velocity(1, .0625f * f.unit, -.125f * f.unit));
    CHECK(f.weight(-.81f) > 0 && f.weight(1) > 0);
    CHECK(f.velocity(0, 0));  // Sky ignores translation.
    draws[0].motion.reset = true;
    draws[1].object_id    = {13};
    CHECK(f.draw(draws) && f.weight(1) == code(surface) && f.weight(-.81f) == code(surface));
    draws[0].motion    = {};
    draws[0].object_id = draws[1].object_id;
    CHECK(f.draw(draws) && f.weight(1) == code(surface) && f.weight(-.81f) == code(surface));
    draws[0].object_id = {12};
    CHECK(f.draw(draws) && f.weight(-.81f) == code(surface));  // Ambiguous predecessor.
    CHECK(f.draw(draws) && f.weight(-.81f) > 0);
    draws[1].material.material_id = {80};
    draws[0].motion.reactive      = true;
    CHECK(f.draw(draws) && f.weight(-.81f) == code(surface) && f.weight(1) == code(reactive));
    draws[0].motion = {};
    CHECK(f.draw(draws) &&
          f.weight(1) == code(surface));  // Last frame's reactive pixel cannot leak.
    draws[0].material.alpha = {AlphaMode::blend, .5f};
    CHECK(f.draw(draws) && f.weight(1) == code(reactive));
    draws[0].material.alpha = {AlphaMode::mask, 0, .5f};
    CHECK(f.draw(draws) && f.weight(1) == code(surface));
    CHECK(f.draw(draws) && f.weight(1) > 0);
    // A co-moving decal can use the motion of the opaque wall behind it.
    // Independently moving translucent content cannot.
    auto decal           = f.item(500, 0, {0, 0, 1});
    decal.position.z     = .01f;
    decal.material.alpha = {AlphaMode::blend, .35f};
    std::array layers{f.item(501), decal};
    CHECK(f.draw(layers) && f.draw(layers) && f.draw(layers));
    CHECK(f.weight() > .5f);
    layers[1].position.x += .125f;
    CHECK(f.draw(layers) && f.weight() == code(reactive));
    CHECK(f.draw(layers) && f.draw(layers) && f.weight() > .5f);
    CHECK(f.draw(std::span(layers).first(1)) && f.weight() == code(surface));
    light.reactive_sky = true;
    CHECK(f.draw(draws) && f.weight(1) == code(reactive));
    light.reactive_sky = false;
    eye.position.x     = 0;
    CHECK(f.draw());
    eye.yaw = .2f;
    CHECK(f.draw() && f.info.previous_temporal && f.weight(0) > 0);
    CHECK(std::abs(f.channel(f.data.motion, 0, 0) + std::tan(.2f) * f.unit * 4) < .15);
    CHECK(f.weight(3) == code(outside));
    eye.yaw = 1.3f;
    CHECK(f.draw() && !f.info.previous_temporal && f.weight() == code(cold));
    eye.yaw = 0;
    app.reset_history();
    CHECK(f.draw(draws) && !f.info.previous_temporal && f.weight() == code(cold));
    CHECK(app.render(eye, draws, {}, Lighting{.shadows = false}));
    CHECK(f.draw(draws) && !f.info.previous_temporal);
    return 0;
}

// A small sideways step prevents the fixed-eye shortcut. Near the horizon
// the sample moves several metres in depth as the jitter cycles, although
// the distance at the center of this output pixel never changes.
int grazing(Fixture& f) {
    f.app.reset_history();
    const Quad ground{{{{-200, -1, 1}, {0, 1, 0}},
                       {{200, -1, 1}, {0, 1, 0}},
                       {{200, -1, -100}, {0, 1, 0}},
                       {{-200, -1, -100}, {0, 1, 0}}}};
    auto d = f.item(6060);
    d.mesh = {};
    CHECK(f.app.set_mesh(d.mesh, ground, indices));
    const auto eye = f.eye;
    for (int i = 0; i <= 8; ++i) {
        f.eye.position.x += .001f;
        CHECK(f.draw({&d, 1}));
        const auto& motion   = f.data.motion;
        const auto pixel     = size_t(motion.height / 2 + 4) * motion.width + motion.width / 2;
        const float expected = std::log2(motion.height / 4.5f);
        CHECK(std::abs(motion.rgba[4 * pixel + 3] - expected) < .01f);
        if (!i) continue;
        CHECK(std::abs(motion.rgba[4 * pixel + 2] - expected) < .01f);
        CHECK(f.data.result.rgba[4 * pixel + 3] > .8f);
    }
    f.eye = eye;
    CHECK(f.app.release_mesh(d.mesh));
    return 0;
}

int deform(Fixture& f) {
    f.app.reset_history();
    auto d      = f.item(99);
    auto render = [&] { return f.draw({&d, 1}); };
    CHECK(render());
    const auto original = quad();
    std::array<Vec3, 4> prior;
    std::ranges::transform(original, prior.begin(), &SurfaceVertex::position);
    CHECK(f.app.set_mesh(d.mesh, quad(.125f), indices));
    d.motion.previous_positions = prior;
    CHECK(render() && f.velocity(0, .125f * f.unit) && f.weight() > 0);
    // Mesh identity is stable through replacements. Unknown topology is not.
    d.motion = {};
    CHECK(f.app.set_mesh(d.mesh, original, indices));
    CHECK(render() && f.velocity(0, 0) && f.weight() == code(surface));
    CHECK(render() && f.weight() > 0);
    // A single object self-occludes. Remove its front quad by moving just
    // those vertices, leaving the newly visible back quad at its old depth.
    std::array<SurfaceVertex, 8> both{};
    std::ranges::copy(original, both.begin());
    std::ranges::copy(quad(0, 1), both.begin() + 4);
    constexpr uint32_t two[] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    CHECK(f.app.set_mesh(d.mesh, both, two) && render() && render());
    std::array<Vec3, 8> previous;
    std::ranges::transform(both, previous.begin(), &SurfaceVertex::position);
    // Put the edge one pixel right of center. Even within the same mesh,
    // this depth discontinuity must not be mistaken for a sloping surface.
    const float shift = .52f + .75f / f.unit;
    std::ranges::copy(quad(shift, 1), both.begin() + 4);
    d.motion.previous_positions = previous;
    CHECK(f.app.set_mesh(d.mesh, both, two));
    CHECK(render() && f.weight() == code(depth) && f.velocity(0, 0));
    CHECK(f.velocity(1.f / f.unit, shift * f.unit * (4.f / 3.f)));
    CHECK(f.app.set_mesh(d.mesh, original, indices));
    d.motion = {};
    // A moving red foreground uncovers a stationary green surface. Test
    // actual color so a correct diagnostic flag alone cannot pass this check.
    auto back    = f.item(100, 0, {0, 1, 0});
    back.scale.x = 5;
    d.position.z = 1;
    std::array layers{d, back};
    CHECK(f.draw(layers) && f.draw(layers));
    CHECK(f.channel(f.data.result, 0, 0) > .6f);
    layers[0].position.x = 1.25f;
    CHECK(f.draw(layers) && f.weight() == code(surface));
    CHECK(f.channel(f.data.result, 0, 0) < .001f && f.channel(f.data.result, 0, 1) > .6f);
    // Same meshes, unchanged transforms. Stepping left moves the front
    // edge twelve pixels and the back surface nine. The newly exposed
    // strip must show green immediately, with no red foreground history.
    layers[0].position.x = .52f;
    CHECK(f.draw(layers) && f.draw(layers));
    const auto eye = f.eye;
    f.eye.position.x -= 9 / f.unit;
    const float strip = 10 / f.unit;
    CHECK(f.draw(layers) && f.velocity(strip, 9) && f.weight(strip) == code(surface));
    CHECK(f.channel(f.data.result, strip, 0) < .001f && f.channel(f.data.result, strip, 1) > .6f);
    f.eye = eye;
    // A removed occluder invalidates its old pixels, even with a fixed eye.
    CHECK(f.draw(layers) && f.draw(layers));
    CHECK(f.draw(std::span(layers).last(1)) && f.weight(strip) == code(surface));
    CHECK(f.channel(f.data.result, strip, 0) < .001f);
    return 0;
}
int actors(Fixture& f) {
    f.app.reset_history();
    Draw red = f.item(0), green = f.item(0, 0, {0, 1, 0});
    red.material.material_id   = {20};
    green.material.material_id = {21};
    std::array models{InstanceModel{red, red, 0, 1, 20}, InstanceModel{green, green, 0, 1, 20}};
    std::array<Instance, 3> actors{};
    actors[0].position.x = -1;
    actors[1].position.x = 1;
    actors[1].model = actors[1].pose = 1;
    actors[2].position.x             = 1000;  // Culled, still participates in the permutation.
    for (uint32_t i = 0; i < actors.size(); ++i)
        actors[i].object_id = {101 + i};
    std::array poses{translate(0), translate(.125f)};
    InstanceScene scene{models, actors, poses, 1, Submission::GpuCull};
    CHECK(f.draw({}, scene) && f.weight(-1) == code(cold));
    // All three tables change order independently. The previous bone matrix
    // no longer exists anywhere in the input by the time render() is called.
    const auto ordinary = f.item(101, 2.5f);
    std::span<const Draw> extra{&ordinary, 1};
    for (auto mode : {Submission::GpuOcclusion, Submission::Individual, Submission::Instanced,
                      Submission::Indirect, Submission::GpuCull}) {
        scene.submission = mode;
        std::ranges::reverse(models);
        std::rotate(actors.begin(), actors.begin() + 1, actors.end());
        std::ranges::reverse(poses);
        for (auto& a : actors) {
            a.model ^= 1;
            a.pose ^= 1;
            if (a.object_id.value == 101) {
                a.position.x += .03125f;
                poses[a.pose][12] += .0625f;
                poses[a.pose][13] += .03125f;
            } else if (a.object_id.value == 102) {
                a.position.x -= .0625f;
                poses[a.pose][12] -= .03125f;
                poses[a.pose][13] -= .0625f;
            }
        }
        CHECK(f.draw(extra, scene));
        CHECK(f.velocity(-.75f, .09375f * f.unit, -.03125f * f.unit));
        CHECK(f.velocity(.85f, -.09375f * f.unit, .0625f * f.unit));
        CHECK(f.weight(-.75f) > .3f && f.weight(.85f) > .3f);
        CHECK(f.channel(f.data.result, -.75f, 0) > .6f && f.channel(f.data.result, .85f, 1) > .6f);
    }
    for (auto& m : models)
        m.lod_distance = 0;
    CHECK(f.draw({}, scene) && f.weight(-.75f) == code(surface) && f.weight(.85f) == code(surface));
    CHECK(f.draw({}, scene) && f.weight(-.75f) > .8f && f.weight(.85f) > .8f);
    const ObjectId teleport{101};
    scene.reset_motion = {&teleport, 1};
    CHECK(f.draw({}, scene) && f.weight(-.75f) == code(surface) && f.weight(.85f) > .8f);
    scene.reset_motion = {};
    for (auto& a : actors)
        if (a.object_id.value == 102) a.object_id = {};
    CHECK(f.draw({}, scene) && f.weight(-.75f) > .8f && f.weight(.85f) == code(surface));
    return 0;
}

int jitteredLighting(Fixture& f) {
    auto& app = f.app;
    // Small finite lights cross tile boundaries in an odd, scaled viewport.
    // Restart the sample sequence for each path and compare linear color at
    // every jitter offset, before resolve or temporal filtering can hide an error.
    std::array<PointLight, 96> points;
    for (size_t i = 0; i < points.size(); ++i) {
        auto& p     = points[i];
        p.position  = {.49f * (float(i % 12) - 5.5f), .49f * (float(i / 12) - 3.5f), .18f};
        p.range     = .47f;
        p.radius    = .1f;
        p.intensity = {.33f, .16f, .24f};
    }
    auto wall           = f.item(881, 0, {1, 1, 1});
    wall.scale          = {7, 4, 1};
    wall.material.unlit = false;
    auto light          = f.light;
    light.render_scale  = .615f;
    light.environment   = 0;
    light.sun_radiance  = {};
    light.points        = points;
    std::array<HdrImage, 8> reference;
    auto has = [](const graph::Inspection& info, const char* name) {
        return std::ranges::any_of(info.plan.steps,
                                   [&](const auto& step) { return step.name == name; });
    };
    for (auto mode : {LightMode::all, LightMode::clustered, LightMode::single_pass}) {
        light.light_mode = mode;
        app.reset_history();
        CHECK(app.render(f.eye, {&wall, 1}, {}, light));
        const auto graph = app.inspect_graph();
        CHECK(has(graph, "Depth and motion") == (mode != LightMode::single_pass));
        CHECK(has(graph, "Motion vectors") == (mode == LightMode::single_pass));
        CHECK(has(graph, "Light assignment") == (mode == LightMode::clustered));
        for (auto& expected : reference) {
            HdrImage raw;
            CHECK(app.render(f.eye, {&wall, 1}, {}, light, nullptr, {}, &raw));
            CHECK(raw.width == graph.render_width && raw.height == graph.render_height);
            if (mode == LightMode::all) {
                float maximum = 0;
                for (size_t i = 0; i < raw.rgba.size(); i += 4)
                    maximum = std::max(maximum, raw.rgba[i]);
                CHECK(maximum > .1f);
                expected = std::move(raw);
            } else
                CHECK(raw.rgba == expected.rgba);
        }
    }
    light.antialiasing = false;
    CHECK(app.render(f.eye, {&wall, 1}, {}, light));
    CHECK(has(app.inspect_graph(), "Upscale") && !app.inspect_graph().previous_temporal);
    light.antialiasing = true;
    light.temporal_aa  = false;
    CHECK(app.render(f.eye, {&wall, 1}, {}, light));
    CHECK(has(app.inspect_graph(), "Spatial AA") && !app.inspect_graph().previous_temporal);
    return 0;
}

int scaling(Fixture& f) {
    f.app.reset_history();
    auto& app              = f.app;
    auto& light            = f.light;
    auto d                 = f.item(20);
    light.effect           = {1};
    light.parameters[0][0] = 1;
    std::span<const Draw> draws{&d, 1};
    CHECK(f.draw(draws));
    CHECK(!f.info.previous_history && !f.info.previous_temporal);
    auto last          = f.info.submission;
    unsigned prevWidth = f.info.render_width;
    // Leave both slots running. A new render extent invalidates the effect's
    // raw history but keeps the native AA history and velocity in output pixels.
    for (const float scale : {1.f, .875f, .75f, .75f, .5f, .6f, 1.f, .5f, 1.f}) {
        light.render_scale = scale;
        CHECK(app.render(f.eye, draws, {}, light));
        const auto graph = app.inspect_graph();
        CHECK(graph.render_width == uint32_t(std::round(app.stats().width * scale)));
        CHECK(graph.previous_history == (prevWidth == graph.render_width ? last : 0));
        CHECK(graph.previous_temporal == last && graph.history_images >= 6 &&
              graph.history_images <= 8);
        // Depth, scene HDR, resolved, vectors, IDs and an optional retained mask per slot.
        CHECK(graph.pooled_images <= 6 * app.stats().frames_in_flight);
        last      = graph.submission;
        prevWidth = graph.render_width;
    }
    light.render_scale = .61f;
    d.position.x       = .125f;
    HdrImage linear;
    CHECK(f.draw(draws, {}, &linear) && f.info.previous_temporal == last &&
          !f.info.previous_history);
    CHECK(linear.width == f.data.motion.width && linear.height == f.data.motion.height);
    CHECK(f.velocity(0, .125f * f.unit) && f.weight() > 0);
    CHECK(f.draw(draws) && f.info.previous_history && f.info.previous_temporal);
    light.effect = {};
    CHECK(f.draw(draws) && !f.info.previous_history && !f.info.previous_temporal);
    light.render_scale = 1;
    for (auto view : {TemporalView::motion, TemporalView::rejection, TemporalView::weight,
                      TemporalView::color}) {
        light.temporal_view = view;
        CHECK(f.draw(draws) && f.info.previous_temporal && f.weight() > .8f);
        CHECK(f.channel(f.data.result, 0, 0) > .6 && f.channel(f.data.result, 0, 1) < .01);
    }
    CHECK(app.release_assets());
    const auto report = app.inspect_graph();
    CHECK(!report.pooled_bytes && !report.history_bytes && !report.previous_temporal);
    return 0;
}

VKAPI_ATTR VkResult VKAPI_CALL reject(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}
int recovery() {
    std::unique_ptr<platform::Window, decltype(&platform::destroy_window)> window(
        platform::create_window(320, 200, "Temporal recovery"), platform::destroy_window);
    CHECK(window);
    VulkanState state;
    CHECK(state.init(window.get(), true) == VK_SUCCESS);
    Lighting light;
    light.shadows     = false;
    light.temporal_aa = true;
    TemporalImage image;
    Camera eye;
    auto render = [&] { return state.drawFrame(eye, {}, {}, light, nullptr, {}, nullptr, &image); };
    CHECK(render() == VK_SUCCESS);
    const auto real      = state.context.submit;
    state.context.submit = reject;
    eye.yaw              = .35f;
    CHECK(state.drawFrame(eye, {}, {}, light) == VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(state.stats.submitted == 1 && state.graph.inspect().submission == 1);
    state.context.submit = real;
    eye.yaw              = 0;
    CHECK(render() == VK_SUCCESS);
    const auto info = state.graph.inspect();
    CHECK(info.previous_temporal == 1 && std::abs(info.jitter_x - 7.f / 128) < .00001f);
    // A high-contrast sky can be clipped toward the current neighborhood.
    // Check full coverage and zero motion separately from the mean confidence.
    float maxVelocity = 0, minWeight = 1;
    double sum = 0;
    for (size_t i = 0; i < image.motion.rgba.size(); i += 4) {
        maxVelocity = std::max(maxVelocity,
                               std::abs(image.motion.rgba[i]) + std::abs(image.motion.rgba[i + 1]));
        minWeight   = std::min(minWeight, image.result.rgba[i + 3]);
        sum += image.result.rgba[i + 3];
    }
    const auto weight = 4 * sum / image.motion.rgba.size();
    std::cout << "Retry sky max motion " << maxVelocity << " px, minimum weight " << minWeight
              << ", mean " << weight << "\n";
    CHECK(maxVelocity < .01f && minWeight >= 0 && weight > .8);
#ifdef _WIN32
    const auto hwnd = GetActiveWindow();
    CHECK(hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId());
    ShowWindow(hwnd, SW_MINIMIZE);
    platform::poll_events(window.get());
    CHECK(state.drawFrame(eye, {}, {}, light) == VK_SUCCESS && state.stats.submitted == 2);
    ShowWindow(hwnd, SW_RESTORE);
    platform::poll_events(window.get());
    CHECK(render() == VK_SUCCESS && state.graph.inspect().previous_temporal == 2);
    CHECK(SetWindowPos(hwnd, nullptr, 0, 0, 533, 361, SWP_NOMOVE | SWP_NOZORDER));
    platform::poll_events(window.get());
    CHECK(render() == VK_SUCCESS && !state.graph.inspect().previous_temporal);
    CHECK(image.result.width != info.render_width && image.result.rgba[3] == code(cold));
    CHECK(render() == VK_SUCCESS && state.graph.inspect().previous_temporal == 4);
#endif
    return 0;
}
}  // namespace
int main(int argc, char**) {
    for (auto slots : {1u, 2u}) {
        Fixture f;
        if (f.init(slots)) return 1;
        if (argc > 1) {
            if (!f.app.stats().gpu_geometry) return 77;
            f.light.geometry = slots == 1 ? GeometryMode::predict : GeometryMode::gpu;
        }
        if (rigid(f) || stationary(f) || trailingEdge(f) || distantCoverage(f) || glassMotion(f) ||
            referenceGrid(f) || grazing(f) || deform(f) || actors(f) ||
            (slots == 2 && jitteredLighting(f)) || scaling(f))
            return 1;
    }
    return argc == 1 ? recovery() : 0;
}
