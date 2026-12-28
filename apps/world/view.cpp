#include "view.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace island {
using namespace engine;
namespace {
Mesh shape(Engine& app, std::initializer_list<std::pair<float, float>> rings) {
    std::vector<SurfaceVertex> v;
    std::vector<uint32_t> indices;
    constexpr unsigned sides = 7;
    for (auto [y, r] : rings) {
        const auto base = uint32_t(v.size());
        for (unsigned i = 0; i < sides; ++i) {
            const float angle = i * (2 * std::numbers::pi_v<float> / sides);
            const float x = std::cos(angle), z = std::sin(angle);
            v.push_back({{r * x, y, r * z}, {x, y + .1f, z}});
            if (!base) continue;
            auto a = base + i, b = base + (i + 1) % sides;
            indices.insert(indices.end(), {a - sides, a, b, b, b - sides, a - sides});
        }
    }
    Mesh result;
    if (!app.set_mesh(result, v, indices)) throw std::runtime_error("cannot upload scenery");
    return result;
}
}  // namespace
View::View(Engine& app) : app_(app) {
    cube_    = app.load_mesh("block.gltf");
    texture_ = app.load_texture("stone.png");
    crown_   = shape(app, {{-.08f, 0}, {0, 1}, {1, 0}});
    boulder_ = shape(app, {{-.4f, .7f}, {.28f, 1}, {.91f, .58f}, {1, 0}});
    if (!cube_.id || !texture_.id) throw std::runtime_error("missing sandbox assets");
}
void View::rebuild(const terrain::Heightmap& surface) {
    using namespace terrain;
    std::vector<SurfaceVertex> vertices;
    std::vector<uint32_t> indices;
    vertices.reserve(samples);
    indices.reserve(6 * cells * cells);
    for (int z = 0; z < side; ++z)
        for (int x = 0; x < side; ++x) {
            vertices.push_back({surface.vertex(x, z), {0, 1, 0}});
            if (x == cells || z == cells) continue;
            const auto a = uint32_t(index(x, z));
            indices.insert(indices.end(), {a, a + side, a + 1, a + 1, a + side, a + side + 1});
        }
    if (!app_.set_mesh(ground_, vertices, indices))
        throw std::runtime_error("cannot update heightmap");
}

void View::draw(Mesh shape, Vec3 p, Vec3 size, Vec3 color, float yaw) {
    draws_.push_back({shape, {texture_, color}, p, size, yaw});
}

bool View::render(const Snapshot& frame, const Camera& camera, float time, const char* capture) {
    const auto& map = *frame.map;
    if (uploaded_ != map.terrain) {
        rebuild(*map.terrain);
        uploaded_ = map.terrain;
    }
    draws_.clear();
    draw(ground_, {}, {1, 1, 1}, {1, 1, 1});
    draws_.back().material.parameters.y = 1;
    draw(cube_, {0, map.water - .1f, 0}, {184, .2f, 184}, {1, 1, 1});
    draws_.back().material.parameters.y = 2;
    for (const auto& site : map.sites) {
        const auto p = map.ground(site.x, site.z);
        if (site.kind == Kind::spawn) {
            const float pole = 2.9f;
            draw(cube_, p + Vec3{0, 1.1f, 0}, {.115f, 3.6f, .115f}, {.25f, .12f, .045f});
            draw(cube_, p + Vec3{.62f, pole - .36f, 0}, {1.24f, .68f, .09f}, {1.5f, .125f, .04f});
            draw(cube_, p + Vec3{.62f, pole - .36f, .055f}, {.16f, .68f, .035f}, {1.4f, .9f, .35f});
            draw(crown_, p + Vec3{-.72f, -.17f, 0}, {.87f, 1.48f, .87f}, {1.15f, .55f, .16f});
            continue;
        }
        for (int i = 0; i < site.amount; ++i) {
            const float angle = i * 2.39996f + site.id;
            const float r     = .93f * site.radius * std::sqrt(float(i) / site.amount);
            const auto q  = map.ground(site.x + r * std::cos(angle), site.z + r * std::sin(angle));
            const float k = .81f + .22f * std::cos(7.f * i + site.id);
            if (site.kind == Kind::timber) {
                draw(cube_, q, {.19f * k, 1.55f * k, .19f * k}, {.31f, .136f, .043f}, angle);
                draw(crown_, q + Vec3{0, .43f * k, 0}, {.7f * k, 1.64f * k, .7f * k},
                     {.018f, .19f, .11f}, angle);
                draw(crown_, q + Vec3{0, 1.08f * k, 0}, {.53f * k, 1.56f * k, .53f * k},
                     {.046f, .38f, .15f}, angle);
            } else {
                draw(boulder_, q, {.72f * k, .95f * k, .67f * k}, {.42f, .45f, .53f}, angle);
            }
        }
    }
    if (auto courier = frame.courier) {
        const auto p = *courier;
        draw(cube_, p + Vec3{0, .49f, 0}, {.42f, .68f, .39f}, {1.55f, .28f, .018f});
        draw(cube_, p + Vec3{0, .96f, 0}, {.45f, .4f, .44f}, {1.4f, 1.1f, .77f});
        draw(cube_, p + Vec3{0, 1.2f, 0}, {.64f, .14f, .58f}, {.05f, .078f, .14f});
    }
    Lighting lighting{.sun_direction = {-.52f, 1, .4f}, .effect = {1}, .shadow_extent = 27};
    lighting.parameters[6] = {map.water, time, 0, 0};
    return app_.render(camera, draws_, {}, lighting, capture);
}
}  // namespace island
