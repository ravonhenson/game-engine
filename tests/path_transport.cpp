#include <algorithm>
#include <limits>

#include "path_test.h"

namespace {
using namespace test;
// At normal incidence a roughness-one unit conductor has f*cos=1/(4*pi).
int delta() {
    Scene scene;
    add(scene, -1).material.metallic = 1;
    PathTracer tracer(std::move(scene));
    auto l         = dark();
    l.sun_radiance = white * (4 * pi);
    tracer.render({}, l, center(), 1);
    CHECK(close(tracer.image().pixels[0], white));
    CHECK(close(*tracer.focus_distance({}), 1.f));
    Camera past;
    past.nearest = 1.1f;
    CHECK(!tracer.focus_distance(past));
    past.nearest  = .01f;
    past.farthest = .9f;
    CHECK(!tracer.focus_distance(past));
    past.farthest = 0;
    CHECK(rejects([&] { (void)tracer.focus_distance(past); }));
    CHECK(tracer.stats().rays == 1 && tracer.stats().shadow_rays == 1);
    CHECK(tracer.image(Layer::indirect).pixels[0] == Vec3{});
    PointLight point{{}, {4 * pi, 0, 0}};
    point.range  = 2;
    point.radius = 1;
    SpotLight spot{{}, {0, 4 * pi, 0}};
    l.sun_radiance = {};
    l.points       = {&point, 1};
    l.spots        = {&spot, 1};
    tracer.render({}, l, center(), 1);
    CHECK(tracer.stats().samples == 1 && close(tracer.image().pixels[0], {.46875f, 1, 0}));
    spot.direction = {0, 0, 1};
    point.range    = .5f;
    tracer.render({}, l, center(), 1);
    CHECK(tracer.stats().samples == 1 && tracer.image().pixels[0] == Vec3{});
    l.exposure = 4;  // The film is pre-exposure.
    tracer.render({}, l, center(), 2);
    CHECK(tracer.stats().samples == 3);
    l.effect.slot = 1;
    CHECK(rejects([&] { tracer.render({}, l, center(), 1); }));
    CHECK(tracer.stats().samples == 3);
    return 0;
}
// A receiver at z=-4 views the lamp through the edge of a blocker at z=-2.
// The center direction is blocked. Part of a finite sphere remains visible.
int finiteSource() {
    Scene scene;
    add(scene, -4);
    auto& blocker      = add(scene, -2);
    blocker.position.x = 1.97f;
    PathTracer tracer(std::move(scene));
    auto l = dark();
    PointLight point{{2, 0, 0}, white * 20};
    l.points    = {&point, 1};
    auto render = [&](unsigned n) {
        tracer.render({}, l, center(), n);
        return tracer.image(Layer::primary).pixels[0].x;
    };
    CHECK(render(1) == 0);
    point.radius = std::sqrt(20.f);
    CHECK(render(16) == 0);
    point.source_radius = .5f;
    const float soft    = render(4096);
    point.cast_shadows  = false;
    const float clear   = render(4096);
    CHECK(clear > 0 && soft > .25f * clear && soft < .6f * clear);
    point.cast_shadows = true;
    point.radius       = 0;
    CHECK(close(render(4096), 2 * soft, .0001f));
    SpotLight spot{point.position, point.intensity, 0, {-.5f, 0, -1}, .35f, .7f};
    spot.source_radius = point.source_radius;
    l.points           = {};
    l.spots            = {&spot, 1};
    CHECK(close(render(4096), 2 * soft, .0001f));
    spot.source_radius = 0;
    CHECK(render(1) == 0);
    spot.source_radius = -1;
    CHECK(rejects([&] { render(1); }));
    point.source_radius = std::numeric_limits<float>::infinity();
    l.points            = {&point, 1};
    l.spots             = {};
    CHECK(rejects([&] { render(1); }));

    // A ray to a point hits this panel. Every ray to the visible part of a
    // sphere ends before the panel, which lies entirely inside the source.
    Scene enclosed;
    add(enclosed, -4);
    add(enclosed, -.1f, .05f).position.x = 1.95f;
    tracer.set_scene(std::move(enclosed));
    point.source_radius = 0;
    CHECK(render(1) == 0);
    point.source_radius     = .5f;
    const auto unobstructed = render(256);
    point.cast_shadows      = false;
    CHECK(unobstructed > 0 && close(unobstructed, render(256)));
    return 0;
}
int skyDistance() {
    auto l        = dark();
    l.environment = 1;
    auto run      = [&](bool nearPanel, bool farPanel, float start, Vec3& reference, Vec3& result) {
        Scene scene;
        add(scene, -1);
        scene.panorama = {1, 1, {white}};
        if (nearPanel) add(scene, .1f, 10);
        if (farPanel) add(scene, 2.f, 100);
        PathTracer tracer(std::move(scene), 1);
        auto settings = center();
        tracer.render({}, l, settings, 4096);
        const auto beauty = tracer.image().pixels;
        reference         = tracer.image(Layer::diffuse_sky).pixels[0];
        CHECK(tracer.image(Layer::distant_diffuse_sky).pixels[0] == reference);
        settings.sky_visibility_start = start;
        tracer.render({}, l, settings, 4096);
        CHECK(tracer.stats().samples == 4096 && tracer.image().pixels == beauty &&
                   tracer.image(Layer::diffuse_sky).pixels[0] == reference);
        result                        = tracer.image(Layer::distant_diffuse_sky).pixels[0];
        settings.sky_visibility_start = -1;
        CHECK(rejects([&] { tracer.render({}, l, settings, 1); }));
        return 0;
    };
    Vec3 reference, skipped;
    CHECK(run(false, false, 2, reference, skipped) == 0 && reference == skipped &&
          reference.x > .8f);
    CHECK(run(true, false, 2, reference, skipped) == 0 && reference.x < .03f && skipped.x > .55f);
    CHECK(run(true, true, 2, reference, skipped) == 0 && skipped.x < .01f);
    CHECK(run(true, false, .5f, reference, skipped) == 0 && reference == skipped);
    return 0;
}

int furnace() {
    Scene scene;
    add(scene, -1).material.metallic = 1;
    scene.panorama                   = {1, 1, {white}};
    PathTracer tracer(std::move(scene));
    auto l        = dark();
    l.environment = 1;
    auto settings = center();
    // Integral over the lit hemisphere: int_0^1 x/(1+x) dx.
    const float expected = 1 - std::log(2.f);
    tracer.render({}, l, settings, 16);
    const float early = tracer.image().pixels[0].x;
    tracer.render({}, l, settings, 65536 - 16);
    const auto final = tracer.image().pixels[0];
    std::cout << "Unit environment 16 spp " << early << " 65536 spp " << final.x << " expected "
              << expected << "\n";
    CHECK(close(final, white * expected, .003f));
    CHECK(tracer.image(Layer::environment).pixels[0] == final);
    CHECK(tracer.image(Layer::direct).pixels[0] == Vec3{});
    l.environment = 2;
    tracer.render({}, l, settings, 65536);
    CHECK(tracer.stats().samples == 65536 && close(tracer.image().pixels[0], final * 2));
    settings.bounces = 3;
    tracer.render({}, l, settings, 1);
    CHECK(tracer.stats().samples == 1);
    return 0;
}
// Independent midpoint quadrature of the exact projected area integral.
// The emitter is behind the eye. Both next-event and BSDF paths can reach it.
int emitter() {
    Scene scene;
    add(scene, -1).material.metallic = 1;
    const Vec3 power{12, 6, 3};
    add(scene, 1).material.emissive = power;
    PathTracer tracer(std::move(scene));
    CHECK(tracer.stats().light_triangles == 2 && tracer.stats().unique_triangles == 2 &&
          tracer.stats().triangles == 4);
    double integral     = 0;
    constexpr int steps = 256;
    for (int y = 0; y < steps; ++y)
        for (int x = 0; x < steps; ++x) {
            const double u = (2 * x + 1.) / steps - 1, v = (2 * y + 1.) / steps - 1;
            const double d2 = u * u + v * v + 4, nl = 2 / std::sqrt(d2);
            integral += 2 * nl / (1 + nl) / (4 * pi) * nl / d2 * 4 / (steps * steps);
        }
    tracer.render({}, dark(), center(), 65536);
    std::cout << "Area emitter " << tracer.image().pixels[0].x << " quadrature "
              << integral * power.x << "\n";
    CHECK(close(tracer.image(Layer::direct).pixels[0], power * float(integral), .004f));
    CHECK(tracer.image(Layer::indirect).pixels[0] == Vec3{});
    return 0;
}
// Integrate a mixed GGX/diffuse surface at oblique incidence using a
// uniform grid in solid angle. This reference does not use either sampler.
int glossy() {
    Scene scene;
    auto& mat      = add(scene, -1, 4).material;
    mat.tint       = {.83f, .36f, .09f};
    mat.metallic   = .65f;
    mat.roughness  = .4f;
    scene.panorama = {1, 1, {white}};
    Camera camera;
    camera.yaw      = .85f;
    const double nv = std::cos(camera.yaw), vx = -std::sin(camera.yaw);
    const double alpha2 = std::pow(mat.roughness, 4.);
    auto smith = [&](double c) { return 2 * c / (c + std::sqrt(alpha2 + (1 - alpha2) * c * c)); };
    constexpr int rows = 384, cols = 768;
    const std::array<double, 3> colors{mat.tint.x, mat.tint.y, mat.tint.z};
    std::array<double, 3> integral{};
    for (int j = 0; j < rows; ++j) {
        const double nl = (j + .5) / rows, r = std::sqrt(1 - nl * nl);
        for (int i = 0; i < cols; ++i) {
            double vl = nv * nl + vx * r * std::cos((i + .5) * 2 * std::numbers::pi / cols);
            double vh = std::sqrt((1 + vl) / 2), nh = (nv + nl) / (2 * vh);
            const double distribution = alpha2 / std::pow(1 + (alpha2 - 1) * nh * nh, 2.);
            for (unsigned c = 0; c < 3; ++c) {
                double f0 = .04 * (1 - mat.metallic) + colors[c] * mat.metallic;
                double f  = f0 + (1 - f0) * std::pow(1 - vh, 5.);
                integral[c] += 2 *
                               ((1 - f) * colors[c] * (1 - mat.metallic) * nl +
                                f * distribution * smith(nv) * smith(nl) / (4 * nv)) /
                               (cols * rows);
            }
        }
    }
    PathTracer tracer(std::move(scene), 1);
    auto light        = dark();
    light.environment = 1;
    tracer.render(camera, light, center(), 65536);
    const Vec3 expected{float(integral[0]), float(integral[1]), float(integral[2])};
    auto rgb = tracer.image().pixels[0];
    std::cout << "Oblique GGX red " << rgb.x << " quadrature " << expected.x << "\n";
    CHECK(close(rgb, expected, .004f));
    return 0;
}
// Tiny, brightly lit fixture behind the camera. Integrate the two projected
// GGX factors over its area, independently of light and material sampling.
// Red uses a point with finite range and radius. Green uses a spot cone.
int fixture() {
    Scene scene;
    add(scene, -1).material.metallic = 1;
    constexpr float extent = .18f, gap = .02f;
    add(scene, 1, extent).material.metallic = 1;
    PointLight point{{0, 0, 1 - gap}, {4, 0, 0}, .16f, {}, .012f};
    SpotLight spot{point.position, {0, 12, 0}, 0, {0, 0, 1}, .42f, .86f};
    auto light       = dark();
    light.points     = {&point, 1};
    light.spots      = {&spot, 1};
    auto settings    = center();
    settings.bounces = 1;

    double red = 0, green = 0;
    const double inner = std::cos(spot.inner_angle), outer = std::cos(spot.outer_angle);
    constexpr int steps = 512;
    const double step   = 2. * extent / steps;
    for (int i = 0; i < steps; ++i)
        for (int j = 0; j < steps; ++j) {
            const double x = (i + .5) * step - extent, y = (j + .5) * step - extent;
            const double r2 = x * x + y * y, fromEye = 4 + r2, fromLamp = gap * gap + r2;
            const double v = 2 / std::sqrt(fromEye), l = gap / std::sqrt(fromLamp);
            const double a = v / (2 * pi * (1 + v)), b = l / (pi * (1 + v) * (1 + l));
            const double path = a * b * v / fromEye * step * step;
            const double t    = fromLamp / (point.range * point.range);
            if (t < 1) red += path * 4 * (1 - t * t) / (fromLamp + point.radius * point.radius);
            const double cone = std::clamp((l - outer) / (inner - outer), 0., 1.);
            green += path * 12 * cone * cone / fromLamp;
        }
    PathTracer tracer(scene);
    tracer.render({}, light, settings, 16384);
    const auto result = tracer.image(Layer::indirect).pixels[0];
    std::cout << "Fixture point " << result.x << " quadrature " << red << " spot " << result.y
              << " quadrature " << green << "\n";
    CHECK(close(result, {float(red), float(green), 0}, .002f));
    // An opaque blocker hides the fixture from the eye, but both sources
    // remain on the fixture's side. A light path must test its connection.
    auto& block          = add(scene, .5f);
    block.material.unlit = true;
    block.cast_shadows   = false;
    tracer.set_scene(std::move(scene));
    tracer.render({}, light, settings, 1024);
    CHECK(tracer.image(Layer::indirect).pixels[0] == Vec3{});
    return 0;
}
int bounce() {
    Scene scene;
    add(scene, -1);
    add(scene, 1, 4);
    PathTracer tracer(std::move(scene));
    SpotLight spot{{}, {6, 0, 0}, 0, {0, 0, 1}, .5f, 1.f};
    auto light    = dark();
    light.spots   = {&spot, 1};
    auto settings = center();
    tracer.render({}, light, settings, 64);
    CHECK(tracer.image().pixels[0] == Vec3{});
    settings.bounces = 1;
    tracer.render({}, light, settings, 4096);
    const auto first = tracer.image().pixels[0];
    CHECK(first.x > .01f && first.y == 0 && first.z == 0);
    CHECK(tracer.image(Layer::indirect).pixels[0] == first);
    CHECK(tracer.image(Layer::direct).pixels[0] == Vec3{});
    return 0;
}
}  // namespace
int main() {
    return delta() || finiteSource() || skyDistance() || furnace() || emitter() || glossy() ||
           fixture() || bounce();
}
