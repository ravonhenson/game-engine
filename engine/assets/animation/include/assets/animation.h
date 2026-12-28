#pragma once

#include <string>
#include <vector>

#include "assets/library.h"
#include "engine/animation.h"

namespace assets {
struct NamedClip {
    std::string name;
    engine::animation::Clip clip;
};

struct Rig {
    engine::animation::Skeleton skeleton;
    std::vector<std::string> joint_names;  // Mesh palette order, including unnamed slots.
    std::vector<NamedClip> clips;
    [[nodiscard]] const engine::animation::Clip& clip(std::string_view name) const;
};

// Import the skin bound to the first mesh, matching Library::mesh and model.
// Throws on bad input or unsupported channels. No source buffers are retained.
[[nodiscard]] Rig load_rig(const Catalog& catalog, std::string_view id);
}  // namespace assets
