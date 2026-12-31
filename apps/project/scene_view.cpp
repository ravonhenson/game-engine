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
T resolve(Engine& app, const char* path, T fallback, auto& cache, auto load, std::string& warning) {
    if (!*path) return fallback;
    auto [it, fresh] = cache.try_emplace(path);
    auto& entry      = it->second;
    if (fresh) {
        entry.value = load(path);
        if (!entry.value.id) entry.error = app.asset_error();
    }
    if (entry.value.id) return entry.value;
    if (warning.empty()) warning = entry.error;
    return fallback;
}
// The engine's fly camera keeps a level horizon. Transform its forward axis into
// the desired space, then recover yaw and pitch without inheriting a scale.
Camera look(Vec3 position, Vec3 forward) {
    return {position, std::atan2(forward.x, -forward.z),
            std::atan2(forward.y, std::hypot(forward.x, forward.z))};
}
}  // namespace

Camera scene_camera(const Scene& scene, const Hierarchy& tree) {
    for (const auto& object : scene.objects)
        if (object.components.contains("Camera")) {
            const auto& world = tree.at(object.id).world;
            return look(affine::origin(world), affine::column(world, 2) * -1);
        }
    return home;
}

Pose camera_pose(const Camera& eye, const Mat4& parent_inverse) {
    const auto local =
        look(affine::point(parent_inverse, eye.position),
             affine::vector(parent_inverse, camera_basis(eye.yaw, eye.pitch).forward));
    return {local.position, {local.pitch / radians, local.yaw / radians, 0}};
}

bool View::play(const Scene& scene, const char* capture) {
    const Hierarchy tree(scene);
    const auto eye = scene_camera(scene, tree);
    // Standalone preview and editor play-preview must converge at the same
    // simulation tick, independently of how quickly the window presents.
    if (capture && probes_.enabled)
        for (auto pass = probes_.request.settings.pass; pass < 40; ++pass)
            if (!draw(scene, tree, eye) || probes_.request.settings.pass == pass) return false;
    return draw(scene, tree, eye, capture);
}

View::View(Engine& app) : app_(app), probes_{app} {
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
    models_.clear();
    textures_.clear();
    lightIds_.clear();
    objectIds_.clear();
    probes_.reset();
    grid_ = {};
    initialize();
}

bool View::draw(const Scene& scene, const Hierarchy& tree, Camera camera, const char* capture,
                bool grid) {
    Lighting light;
    points_.clear();
    spots_.clear();
    light.shadows      = false;
    light.sun_radiance = {};
    items_.clear();
    warning_.clear();
    auto identify = [](LightId& id) {
        if (!id) id = LightId::create();
        return id;
    };
    for (const auto& o : scene.objects) {
        const auto& world = tree.at(o.id).world;
        if (const auto* c = o.get<CameraSettings>("Camera")) {
            light.exposure = c->exposure;
        }
        if (const auto* sun = o.get<Sun>("Sun")) {
            const auto direction = affine::column(world, 2);
            light.sun_direction  = direction * (1 / std::sqrt(dot(direction, direction)));
            light.sun_radiance   = sun->color * sun->intensity;
            light.environment    = sun->ambient;
            light.shadows        = sun->shadows;
            light.sun_id         = identify(lightIds_[o.id].sun);
        }
        if (const auto* bulb = o.get<Point>("PointLight")) {
            // Preserve the original point light's 1/(1+d^2) attenuation.
            points_.push_back({affine::origin(world), bulb->color * bulb->power, bulb->range,
                               identify(lightIds_[o.id].point), 1});
        }
        if (const auto* spot = o.get<Spot>("SpotLight")) {
            const float outer = spot->angle * radians;
            const auto id     = identify(lightIds_[o.id].spot);
            spots_.push_back({affine::origin(world), spot->color * spot->power, spot->range,
                              affine::column(world, 2) * -1.f, outer * (1 - spot->softness), outer,
                              id, 1});
        }
        const auto* model = o.get<MeshRenderer>("Mesh");
        if (!model || !model->visible) continue;
        // Reordering or hiding another entity must not move this model's
        // probe history. Assets may be shared, their placements cannot be.
        auto identifyPart = [&](Draw& draw, std::size_t part) {
            if (!probes_.enabled) return;
            auto& ids = objectIds_[o.id];
            while (ids.size() <= part)
                ids.push_back(ObjectId::create());
            draw.object_id = ids[part];
        };
        if (model->materials && *model->model.path) {
            auto [it, fresh] = models_.try_emplace(model->model.path);
            auto& entry      = it->second;
            if (fresh) {
                entry.value = app_.load_model(model->model.path);
                if (entry.value.empty()) entry.error = app_.asset_error();
            }
            if (!entry.value.empty()) {
                std::size_t index = 0;
                for (const auto& part : entry.value) {
                    auto& draw        = items_.emplace_back(part);
                    draw.world_matrix = affine::compose(world, part.matrix());
                    identifyPart(draw, index++);
                }
                continue;
            }
            // Keep the scene editable even if a material dependency is broken.
            if (warning_.empty()) warning_ = o.name + " / " + entry.error;
        }
        Draw d{};
        identifyPart(d, 0);
        d.mesh = resolve(
            app_, model->model.path, shapes_[std::clamp(model->shape, 0, 2)], meshes_,
            [&](auto path) { return app_.load_mesh(path); }, warning_);
        d.world_matrix     = world;
        d.material.texture = resolve(
            app_, model->texture.path, white_, textures_,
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
        guide.ray_mask          = 0;  // Editor-only lines cannot emit into the scene.
        guide.material.texture  = white_;
        guide.material.tint     = {.105f, .14f, .18f};
        guide.material.emission = .32f;
        items_.push_back(guide);
    }
    light.points = points_;
    light.spots  = spots_;
    if (probes_.enabled) {
        // A bounded look-ahead keeps both the camera and the inspected
        // subject covered, without following individual animated objects.
        const auto depth = std::min(8.f, camera.farthest * .5f);
        const auto focus = camera.position + camera_basis(camera.yaw, camera.pitch).forward * depth;
        probes_.apply(light, ProbeGrid::around(focus, 1.f, {12, 8, 12}, 4));
    }
    if (!app_.render(camera, items_, {}, light, capture)) return false;
    probes_.submitted();
    return true;
}
}  // namespace project_view
