#pragma once

#include "assets/library.h"
#include "engine/hierarchy.h"

namespace editor {
// Keep CPU geometry only for meshes inspected or picked in this workspace.
class Picking {
public:
    explicit Picking(const std::filesystem::path& root) : library_(root) {}
    void clear();
    engine::project::Id pick(const engine::project::Scene&, const engine::project::Hierarchy&,
                             engine::Vec3 origin, engine::Vec3 direction);
    // Transform a unit box into the mesh's oriented world bounds.
    engine::Mat4 bounds(const engine::project::Object&, const engine::project::Hierarchy&);

private:
    struct Model {
        std::shared_ptr<const assets::Geometry> geometry;
        engine::Vec3 low{-.5f, -.5f, -.5f}, high{.5f, .5f, .5f};
    };
    assets::Library library_;
    std::map<std::string, Model, std::less<>> models_;
    const Model& resolve(const char* name);
};
}  // namespace editor
