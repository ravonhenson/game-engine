#include "engine/hierarchy.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "engine/transform.h"

namespace engine::project {
namespace {
// Camera and sun angles use the same convention as camera_basis. Positive yaw
// looks toward +X, whereas a positive Y rotation turns the -Z axis toward -X.
// Convert at the local boundary, before composing with any ancestor.
Pose convert_yaw(const Object& object, Pose pose) {
    if (object.components.contains("Camera") || object.components.contains("Sun"))
        pose.rotation.y = -pose.rotation.y;
    return pose;
}

// Decompose Rz * Ry * Rx. A local TRS cannot describe a sheared matrix.
Pose decompose(const Mat4& m) {
    Vec3 x = affine::column(m, 0), y = affine::column(m, 1), z = affine::column(m, 2);
    auto length = [](Vec3 v) { return std::sqrt(dot(v, v)); };
    Pose p{affine::origin(m), {}, {length(x), length(y), length(z)}};
    if (!is_finite(p.position) || !is_finite(p.scale) ||
        std::min({p.scale.x, p.scale.y, p.scale.z}) <= 0)
        throw std::invalid_argument("Cannot preserve a singular transform");
    x = x * (1 / p.scale.x);
    y = y * (1 / p.scale.y);
    z = z * (1 / p.scale.z);
    if (std::abs(dot(x, y)) > 1e-5f || std::abs(dot(x, z)) > 1e-5f || std::abs(dot(y, z)) > 1e-5f)
        throw std::invalid_argument(
            "Keeping world space would require shear. Uncheck Keep world to use local values.");
    const auto h = std::hypot(x.x, x.y);
    p.rotation.y = std::atan2(-x.z, h) / radians;
    if (h > 1e-6f) {
        p.rotation.x = std::atan2(y.z, z.z) / radians;
        p.rotation.z = std::atan2(x.y, x.x) / radians;
    } else {
        p.rotation.z = std::atan2(-y.x, y.y) / radians;
    }
    return p;
}
}  // namespace

Mat4 local_matrix(const Pose& pose) {
    const Vec3 half = pose.rotation * (.5f * radians);
    const float cx = std::cos(half.x), sx = std::sin(half.x);
    const float cy = std::cos(half.y), sy = std::sin(half.y);
    const float cz = std::cos(half.z), sz = std::sin(half.z);
    const Quaternion q{sx * cy * cz - cx * sy * sz, cx * sy * cz + sx * cy * sz,
                       cx * cy * sz - sx * sy * cz, cx * cy * cz + sx * sy * sz};
    return model_matrix({pose.position, q, pose.scale});
}

Hierarchy::Hierarchy(const Scene& scene) {
    nodes_.try_emplace(0);
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
        const auto& object  = scene.objects[i];
        auto [it, inserted] = nodes_.try_emplace(object.id);
        if (!inserted) throw std::invalid_argument("Missing or duplicate entity ID");
        it->second.index  = i;
        it->second.parent = object.parent;
    }
    for (const auto& object : scene.objects) {
        auto parent = nodes_.find(object.parent);
        if (parent == nodes_.end())
            throw std::invalid_argument("Missing parent for " + object.name);
        parent->second.children.push_back(object.id);
    }
    // Iterative traversal handles forward references and arbitrarily deep trees.
    const auto order = subtree(0);
    if (order.size() != nodes_.size()) throw std::invalid_argument("Parent cycle in scene");
    for (Id id : order) {
        if (!id) continue;
        auto& node         = nodes_.at(id);
        const auto& object = scene.objects[node.index];
        node.world         = affine::compose(at(node.parent).world,
                                             local_matrix(convert_yaw(object, object.pose())));
        const auto inverse = affine::inverse(node.world);
        if (!inverse) throw std::invalid_argument("Invalid world transform for " + object.name);
        node.inverse = *inverse;
    }
}

bool Hierarchy::can_parent(Id child, Id parent) const {
    if (!child || !nodes_.contains(child) || !nodes_.contains(parent)) return false;
    for (Id p = parent; p; p = at(p).parent)
        if (p == child) return false;
    return true;
}

std::vector<Id> Hierarchy::subtree(Id id) const {
    std::vector<Id> order;
    if (!id) order.reserve(nodes_.size());
    order.push_back(id);
    for (std::size_t i = 0; i < order.size(); ++i) {
        for (Id child : at(order[i]).children)
            order.push_back(child);
    }
    return order;
}

void Scene::reparent(Id id, Id parent, bool keep_world) {
    const Hierarchy tree(*this);
    if (!tree.can_parent(id, parent)) throw std::invalid_argument("Invalid parent or parent cycle");
    auto& child = objects[tree.at(id).index];
    if (child.parent == parent) return;
    if (keep_world)
        child.pose() = convert_yaw(
            child, decompose(affine::compose(tree.at(parent).inverse, tree.at(id).world)));
    child.parent = parent;
}

Object& Scene::duplicate(Id id) {
    const Hierarchy tree(*this);
    if (!id || !find(id)) throw std::invalid_argument("No entity to duplicate");
    const auto ids   = tree.subtree(id);
    const auto first = objects.size();
    Id next          = std::ranges::max_element(objects, {}, &Object::id)->id;
    std::map<Id, Id> remap;
    for (Id source : ids) {
        do {
            ++next;
        } while (tree.contains(next));
        remap.emplace(source, next);
    }
    objects.reserve(first + ids.size());
    for (Id source : ids) {
        auto copy = objects[tree.at(source).index];
        copy.id   = remap.at(source);
        if (source == id) {
            if (copy.name.size() <= 122) copy.name += " copy";
            copy.pose().position.x = std::min(10000.f, copy.pose().position.x + 1);
        } else
            copy.parent = remap.at(copy.parent);
        objects.push_back(std::move(copy));
    }
    return objects[first];
}

bool Scene::remove(Id id) {
    if (!id || !find(id)) return false;
    const auto ids = Hierarchy(*this).subtree(id);
    const std::set<Id> removed(ids.begin(), ids.end());
    std::erase_if(objects, [&](const Object& o) { return removed.contains(o.id); });
    return true;
}
}  // namespace engine::project
