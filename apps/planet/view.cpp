#include "view.h"

#include <stdexcept>
#include <tuple>

#include "engine/parallel.h"
#include "engine/planet_math.h"

namespace planet_view {
using engine::Vec3;
namespace planet_math = engine::planet;
namespace {
float linear(double display) {
    return float(std::pow(display, 2.2)) + .001f;
}
}  // namespace

void View::upload(const World& world, Layer layer) {
    const auto& [planet, grid] = std::tie(world.planet, world.grid);
    const Paint paint{planet, grid};
    if (world_ != &world || places_.size() != grid.cells.size()) {
        world_ = &world;
        places_.resize(grid.cells.size());
        constexpr std::size_t batch = 4096;
        engine::share_out((places_.size() + batch - 1) / batch, 8, [&](std::size_t n) {
            for (auto i = n * batch; i < std::min((n + 1) * batch, places_.size()); ++i)
                places_[i] = world.surface.from_grid(grid.cells[i], 10);
        });
    }
    std::vector<engine::SurfaceVertex> vertices;
    vertices.reserve(grid.cells.size());
    for (std::int32_t i = 0; i < grid.size(); ++i) {
        const auto p   = places_[i];
        const double r = radius * (1 + relief * planet.water[i] / planet.settings.radius);
        const auto g   = paint.gradient(i);
        const double k = std::sqrt(p.x * p.x + p.z * p.z);
        // Slope toward the east and north. A cell exactly on a pole stays flat.
        const Direction east = k > 1e-9 ? Direction{p.z / k, 0, -p.x / k} : Direction{};
        const auto north     = planet_math::cross(p, east);
        const auto c         = paint.color(layer, i);
        vertices.push_back({{float(p.x * r), float(p.y * r), float(p.z * r)},
                            {linear(c.r), linear(c.g), linear(c.b)},
                            float(planet_math::dot(g, east)),
                            float(planet_math::dot(g, north))});
    }
    if (indices_.empty()) {
        // Every three mutually adjacent cells share one corner of the hex grid.
        indices_.reserve(std::size_t(grid.size()) * 6);
        for (std::int32_t a = 0; a < grid.size(); ++a)
            for (auto b : grid.neighbors[a])
                for (auto c : grid.neighbors[a]) {
                    if (b <= a || c <= b) continue;
                    const auto& near = grid.neighbors[b];
                    if (std::find(near.begin(), near.end(), c) == near.end()) continue;
                    const auto p = grid.cells[a], q = grid.cells[b], r = grid.cells[c];
                    const double side = p.x * (q.y * r.z - q.z * r.y) +
                                        p.y * (q.z * r.x - q.x * r.z) +
                                        p.z * (q.x * r.y - q.y * r.x);
                    for (auto i : {a, side > 0 ? b : c, side > 0 ? c : b})
                        indices_.push_back(uint32_t(i));
                }
    }
    if (!app_.set_mesh(mesh_, vertices, indices_))
        throw std::runtime_error("Cannot upload the planet");
    meters_ = planet.settings.radius;
}

bool View::render(const Orbit& orbit, double altitude, const char* capture,
                  engine::Lighting light) {
    // The planet turns in front of a fixed camera, east to the right and north up.
    const auto x = orbit.east(), y = orbit.north(), z = orbit.focus();
    light.sun_direction = {-.55f, .6f, .85f};
    light.shadows       = false;
    light.effect        = effect;
    light.parameters[0] = {float(x.x), float(y.x), float(z.x), 0};
    light.parameters[1] = {float(x.y), float(y.y), float(z.y), 5};
    light.parameters[2] = {float(x.z), float(y.z), float(z.z), 0};
    light.parameters[3] = {radius, 1, 0, 0};
    engine::Draw draw{mesh_, {app_.white_texture()}, {}};
    // Tilt after spin, as one quaternion.
    const double spin = -orbit.longitude() / 2, tilt = orbit.latitude() / 2;
    const double s = std::sin(spin), c = std::cos(spin), t = std::sin(tilt), u = std::cos(tilt);
    draw.rotation     = {float(t * c), float(u * s), float(t * s), float(u * c)};
    draw.cast_shadows = false;
    draw.object_id    = object_;
    const engine::Camera camera{{0, 0, float(radius * (1 + altitude / meters_))}};
    return app_.render(camera, {&draw, 1}, {}, light, capture);
}
}  // namespace planet_view
