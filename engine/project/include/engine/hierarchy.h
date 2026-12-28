#pragma once

#include "engine/affine.h"
#include "engine/project.h"

namespace engine::project {
inline constexpr float radians = .017453292519943295f;
Mat4 local_matrix(const Pose& pose);

// A resolved snapshot of a scene. The implicit node 0 is the scene root.
class Hierarchy {
public:
    struct Node {
        std::size_t index{};
        Id parent{};
        std::vector<Id> children;
        Mat4 world   = affine::identity;
        Mat4 inverse = affine::identity;
    };
    explicit Hierarchy(const Scene&);
    bool contains(Id id) const { return nodes_.contains(id); }
    const Node& at(Id id) const { return nodes_.at(id); }
    bool can_parent(Id child, Id parent) const;
    std::vector<Id> subtree(Id id) const;

private:
    std::map<Id, Node> nodes_;
};
}  // namespace engine::project
