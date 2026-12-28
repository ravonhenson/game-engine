#include "picking.h"

#include <algorithm>
#include <cmath>

namespace editor {
using namespace engine;
using namespace engine::project;
namespace {
Vec3 vertex(const assets::Vertex& v) {
    return {v.position[0], v.position[1], v.position[2]};
}

struct Ray {
    Vec3 origin, direction;
};

struct Interval {
    float lo = view_near, hi = view_far;
    bool slab(float p, float d, float low, float high) {
        if (d == 0) return p >= low && p <= high;
        const float a = (low - p) / d, b = (high - p) / d;
        lo = std::max(lo, std::min(a, b));
        hi = std::min(hi, std::max(a, b));
        return lo <= hi;
    }
    bool box(Ray r, Vec3 low, Vec3 high) {
        return slab(r.origin.x, r.direction.x, low.x, high.x) &&
               slab(r.origin.y, r.direction.y, low.y, high.y) &&
               slab(r.origin.z, r.direction.z, low.z, high.z);
    }
    bool round(Ray r, bool cylinder) {
        // The box already clips the end caps. A cylinder only needs a radial test in XZ.
        if (cylinder) r.origin.y = r.direction.y = 0;
        const float a = dot(r.direction, r.direction), b = dot(r.origin, r.direction),
                    c = dot(r.origin, r.origin) - .25f;
        if (a == 0) return c <= 0;
        const float disc = b * b - a * c;
        if (disc < 0) return false;
        const float root = std::sqrt(disc);
        lo               = std::max(lo, (-b - root) / a);
        hi               = std::min(hi, (-b + root) / a);
        return lo <= hi;
    }
};

// Two-sided Möller-Trumbore. Keep t in camera depth units even for scaled models.
float triangles(const assets::Geometry& mesh, Ray r, float nearest) {
    auto point = [&](size_t i) { return vertex(mesh.vertices[mesh.indices[i]]); };
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const Vec3 a = point(i), ab = point(i + 1) + a * (-1), ac = point(i + 2) + a * (-1);
        const Vec3 h    = affine::cross(r.direction, ac);
        const float det = dot(ab, h);
        if (std::abs(det) <= 1e-7f * std::sqrt(dot(ab, ab) * dot(h, h))) continue;
        const Vec3 s  = r.origin + a * (-1);
        const float u = dot(s, h) / det;
        if (u < 0 || u > 1) continue;
        const auto q  = affine::cross(s, ab);
        const float v = dot(r.direction, q) / det;
        if (v < 0 || u + v > 1) continue;
        const float t = dot(ac, q) / det;
        if (t >= view_near && t < nearest) nearest = t;
    }
    return nearest;
}
}  // namespace

const Picking::Model& Picking::resolve(const char* name) {
    if (auto it = models_.find(name); it != models_.end()) return it->second;
    auto& model = models_[name];
    if (!*name) return model;
    model.geometry = library_.mesh(name);
    if (!model.geometry) return model;
    model.low = model.high = vertex(model.geometry->vertices.front());
    for (const auto& v : model.geometry->vertices) {
        const auto p = vertex(v);
        model.low    = {std::min(model.low.x, p.x), std::min(model.low.y, p.y),
                        std::min(model.low.z, p.z)};
        model.high   = {std::max(model.high.x, p.x), std::max(model.high.y, p.y),
                        std::max(model.high.z, p.z)};
    }
    return model;
}

void Picking::clear() {
    library_.clear();
    models_.clear();
}

Id Picking::pick(const Scene& scene, const Hierarchy& tree, Vec3 origin, Vec3 direction) {
    Id selected   = 0;
    float nearest = view_far;
    for (const auto& object : scene.objects) {
        const auto* m = object.get<MeshRenderer>("Mesh");
        if (!m || !m->visible) continue;
        const auto& inverse = tree.at(object.id).inverse;
        const Ray ray{affine::point(inverse, origin), affine::vector(inverse, direction)};
        const auto& model = resolve(m->model.path);
        Interval span{view_near, nearest};
        if (!span.box(ray, model.low, model.high)) continue;
        float t = span.lo;
        if (model.geometry)
            t = triangles(*model.geometry, ray, nearest);
        else if (m->shape == 1 || m->shape == 2) {
            if (!span.round(ray, m->shape == 2)) continue;
            t = span.lo;
        }
        if (t < nearest) {
            selected = object.id;
            nearest  = t;
        }
    }
    return selected;
}

Mat4 Picking::bounds(const Object& object, const Hierarchy& tree) {
    const auto& world = tree.at(object.id).world;
    const auto* mesh  = object.get<MeshRenderer>("Mesh");
    if (!mesh || !*mesh->model.path) return world;
    const auto& m = resolve(mesh->model.path);
    return affine::compose(world, model_matrix((m.low + m.high) * .5f, m.high + m.low * (-1), 0));
}
}  // namespace editor
