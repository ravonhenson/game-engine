#include "scene_view.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace project_view {
namespace {
// Generate unit primitives in local space so a fresh project needs no engine assets.
Mesh mesh(Engine& app, int shape) {
    std::vector<SurfaceVertex> vertices;
    std::vector<uint32_t> indices;
    auto quad = [&](SurfaceVertex a, SurfaceVertex b, SurfaceVertex c, SurfaceVertex d) {
        const auto first = uint32_t(vertices.size());
        vertices.insert(vertices.end(), {a, b, c, d});
        indices.insert(indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    };
    if (shape == 3) {
        // Ground guides are depth tested in the world, behind objects and above a floor at y=0.
        constexpr float extent = 10;
        auto v = [](float x, float z) { return SurfaceVertex{{x, .002f, z}, {0, 1, 0}}; };
        for (int i = -10; i <= 10; ++i) {
            const float radius = i == 0 ? .018f : .009f;
            auto strip         = [&](float l, float r, float b, float t) {
                quad(v(l, b), v(l, t), v(r, t), v(r, b));
            };
            strip(i - radius, i + radius, -extent, extent);
            strip(-extent, extent, i - radius, i + radius);
        }
    } else if (shape == 0) {
        for (auto n : std::array<Vec3, 6>{
                 {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}}) {
            const Vec3 x = n.y ? Vec3{1, 0, 0} : Vec3{n.z, 0, -n.x};
            const Vec3 y = n.y ? Vec3{0, 0, -n.y} : Vec3{0, 1, 0};
            auto v       = [&](float u, float t) {
                return SurfaceVertex{n * .5f + x * (u - .5f) + y * (t - .5f), n, u, 1 - t};
            };
            quad(v(0, 0), v(1, 0), v(1, 1), v(0, 1));
        }
    } else {
        constexpr auto pi = std::numbers::pi_v<float>;
        for (int i = 0; i < 40; ++i) {
            const float a = i / 40.f, b = (i + 1) / 40.f;
            auto radius = [](float u) {
                return Vec3{std::cos(2 * pi * u), 0, -std::sin(2 * pi * u)};
            };
            if (shape == 1) {
                auto v = [&](float u, float t) {
                    const float angle = (t - .5f) * pi;
                    auto n            = radius(u) * std::cos(angle) + Vec3{0, std::sin(angle), 0};
                    return SurfaceVertex{n * .5f, n, u, 1 - t};
                };
                for (int j = 0; j < 24; ++j) {
                    const float lo = j / 24.f, hi = (j + 1) / 24.f;
                    quad(v(a, lo), v(b, lo), v(b, hi), v(a, hi));
                }
            } else {
                auto side = [&](float u, float t) {
                    return SurfaceVertex{radius(u) * .5f + Vec3{0, t - .5f, 0}, radius(u), u,
                                         1 - t};
                };
                quad(side(a, 0), side(b, 0), side(b, 1), side(a, 1));
                for (float sign : {-1.f, 1.f}) {
                    const Vec3 up{0, sign, 0};
                    auto cap = [&](Vec3 r) {
                        return SurfaceVertex{(r + up) * .5f, up, .5f + r.x * .5f, .5f + r.z * .5f};
                    };
                    const auto k = uint32_t(vertices.size());
                    vertices.insert(vertices.end(), {cap({}), cap(radius(a)), cap(radius(b))});
                    indices.insert(indices.end(),
                                   {k, k + (sign > 0 ? 1u : 2u), k + (sign > 0 ? 2u : 1u)});
                }
            }
        }
    }
    Mesh result;
    if (!app.set_mesh(result, vertices, indices))
        throw std::runtime_error("Cannot upload primitive");
    return result;
}

template <class T>
T resolve(const char* path, T fallback, std::map<std::string, T>& cache, auto load,
          std::string& warning) {
    if (!*path) return fallback;
    auto [it, fresh] = cache.try_emplace(path);
    if (fresh) it->second = load(path);
    if (it->second.id) return it->second;
    warning = std::string("Cannot load assets/") + path;
    return fallback;
}
}  // namespace

Quaternion rotation(Vec3 degrees) {
    const Vec3 half = degrees * (.5f * radians);
    const float cx = std::cos(half.x), sx = std::sin(half.x);
    const float cy = std::cos(half.y), sy = std::sin(half.y);
    const float cz = std::cos(half.z), sz = std::sin(half.z);
    return {sx * cy * cz - cx * sy * sz, cx * sy * cz + sx * cy * sz, cx * cy * sz - sx * sy * cz,
            cx * cy * cz + sx * sy * sz};
}

Camera scene_camera(const Scene& scene) {
    for (const auto& object : scene.objects)
        if (object.components.contains("Camera")) {
            const auto& pose = object.pose();
            return {pose.position, pose.rotation.y * radians, pose.rotation.x * radians};
        }
    return home;
}

View::View(Engine& app) : app_(app) {
    initialize();
}
void View::initialize() {
    white_ = app_.white_texture();
    if (!white_.id) throw std::runtime_error("Cannot create neutral texture");
    for (int i = 0; i < 3; ++i)
        shapes_[i] = mesh(app_, i);
}
void View::refresh() {
    if (!app_.release_assets()) throw std::runtime_error("Cannot release assets");
    meshes_.clear();
    textures_.clear();
    grid_ = {};
    initialize();
}

bool View::draw(const Scene& scene, Camera camera, const char* capture, bool grid) {
    Lighting light;
    PointLight point{};
    light.shadows      = false;
    light.sun_radiance = {};
    items_.clear();
    warning_.clear();
    for (const auto& o : scene.objects) {
        const Pose& p = o.pose();
        if (const auto* c = o.get<CameraSettings>("Camera")) {
            light.exposure = c->exposure;
        }
        if (const auto* sun = o.get<Sun>("Sun")) {
            light.sun_direction =
                camera_basis(p.rotation.y * radians, p.rotation.x * radians).forward * (-1);
            light.sun_radiance = sun->color * sun->intensity;
            light.environment  = sun->ambient;
            light.shadows      = sun->shadows;
        }
        if (const auto* bulb = o.get<Point>("PointLight")) {
            point = {p.position, bulb->color * bulb->power};
        }
        const auto* model = o.get<MeshRenderer>("Mesh");
        if (!model || !model->visible) continue;
        Draw d{};
        d.mesh = resolve(
            model->model.path, shapes_[std::clamp(model->shape, 0, 2)], meshes_,
            [&](auto path) { return app_.load_mesh(path); }, warning_);
        d.position         = p.position;
        d.rotation         = rotation(p.rotation);
        d.scale            = p.scale;
        d.material.texture = resolve(
            model->texture.path, white_, textures_,
            [&](auto path) { return app_.load_texture(path); }, warning_);
        d.material.tint      = model->color;
        d.material.metallic  = model->metallic;
        d.material.roughness = model->roughness;
        d.material.emission  = model->emission;
        items_.push_back(d);
    }
    if (grid) {
        if (!grid_.id) grid_ = mesh(app_, 3);
        Draw guide{};
        guide.mesh              = grid_;
        guide.cast_shadows      = false;
        guide.material.texture  = white_;
        guide.material.tint     = {.105f, .14f, .18f};
        guide.material.emission = .32f;
        items_.push_back(guide);
    }
    return app_.render(camera, items_, point, light, capture);
}
}  // namespace project_view
