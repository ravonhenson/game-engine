#pragma once
#include <stdexcept>

#include "playback.h"
#include "styles.h"

namespace battlefield {
// Both the replay viewer and the live client borrow these resources for each draw.
struct Field {
    std::vector<engine::Draw> field;
    std::array<engine::InstanceModel, 2> models;
    std::array<engine::Occluder, 2> walls{{{-64, 0, -4, 4.6f, 0}, {4, 0, 64, 4.6f, 0}}};
    std::vector<engine::Mat4> poses = gait();
    explicit Field(engine::Engine& app) {
        using namespace engine;
        field               = app.load_model(ASSET_DIR "battlefield/field.gltf");
        const auto detailed = app.load_mesh(ASSET_DIR "battlefield/footman.gltf");
        const auto proxy    = app.load_mesh(ASSET_DIR "battlefield/footman_far.gltf");
        const std::array colors{app.load_texture(ASSET_DIR "battlefield/coral.png"),
                                app.load_texture(ASSET_DIR "battlefield/lagoon.png")};
        if (field.empty() || !detailed.id || !proxy.id || !colors[0].id || !colors[1].id)
            throw std::runtime_error("unable to load battlefield assets");
        for (unsigned i = 0; i < models.size(); ++i) {
            Draw soldier{detailed, {colors[i]}, {}};
            sandbox::outline(soldier.material);
            Draw distant{proxy, {colors[i]}, {}};
            models[i] = {soldier, distant, 1, 1.28f, 20};
        }
    }
    engine::InstanceScene scene(
        std::span<const engine::Instance> units,
        engine::Submission submission = engine::Submission::Instanced) const {
        return {models, units, poses, joints, submission, walls};
    }
};
}  // namespace battlefield
