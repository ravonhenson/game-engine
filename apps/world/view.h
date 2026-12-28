#pragma once
#include "engine/engine.h"
#include "island/world.h"
namespace island {
class View {
public:
    explicit View(engine::Engine& app);
    bool render(const Snapshot& frame, const engine::Camera& camera, float time,
                const char* capture);

private:
    void rebuild(const engine::terrain::Heightmap& terrain);
    std::shared_ptr<const engine::terrain::Heightmap> uploaded_;
    engine::Engine& app_;
    engine::Mesh ground_, cube_, crown_, boulder_;
    engine::Texture texture_;
    std::vector<engine::Draw> draws_;
    void draw(engine::Mesh shape, Vec3 p, Vec3 size, Vec3 color, float yaw = 0);
};
}  // namespace island
