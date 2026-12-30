#pragma once
#include <cmath>
#include <stdexcept>

#include "infantry.h"
#include "styles.h"

namespace battlefield {
// Both the replay viewer and the live client borrow these resources for each draw.
struct Field {
    // The other three baskets mirror this one across the wall and the road.
    static constexpr engine::Vec3 brazier{4.56f, 3.26f, 1.13f};
    std::vector<engine::Draw> field;
    size_t static_draws = 0;
    std::vector<engine::InstanceModel> models;
    std::array<engine::Occluder, 2> walls{{{-64, 0, -4, 4.6f, 0}, {4, 0, 64, 4.6f, 0}}};
    std::vector<engine::Mat4> poses = gait();
    explicit Field(engine::Engine& app, bool dusk = false) {
        using namespace engine;
        field = app.load_model(dusk ? "battlefield/cinder.gltf" : "battlefield/field.gltf");
        const std::array colors{app.load_texture("battlefield/coral.png"),
                                app.load_texture("battlefield/lagoon.png")};
        if (field.empty() || !colors[0].id || !colors[1].id)
            throw std::runtime_error("unable to load battlefield assets");
        for (const auto& [name, center, radius] :
             std::span{uniforms}.first(dusk ? uniforms.size() : 1)) {
            const std::string path = std::string("battlefield/") + name;
            const auto detailed    = app.load_mesh((path + ".gltf").c_str());
            const auto proxy       = app.load_mesh((path + "_far.gltf").c_str());
            if (!detailed.id || !proxy.id) throw std::runtime_error("unable to load " + path);
            for (unsigned i = 0; i < colors.size(); ++i) {
                Draw soldier{detailed, {colors[i]}, {}};
                sandbox::outline(soldier.material);
                Draw distant{proxy, {colors[i]}, {}};
                if (dusk)
                    soldier.material.parameters.y = distant.material.parameters.y = float(i + 1);
                models.push_back({soldier, distant, center, radius, 20});
            }
        }
        static_draws = field.size();
        if (dusk) {
            const auto flame = app.load_model("battlefield/flame.gltf");
            if (flame.size() != 1) throw std::runtime_error("unable to load the flame mesh");
            for (float x : {-brazier.x, brazier.x})
                for (float z : {-brazier.z, brazier.z}) {
                    auto& draw                 = field.emplace_back(flame.front());
                    draw.object_id             = ObjectId::create();
                    draw.motion.reactive       = true;
                    draw.position              = {x, brazier.y, z};
                    draw.material.emission     = 3;
                    draw.material.parameters.z = 1;
                }
        }
    }
    void animate(float seconds) {
        for (size_t i = static_draws; i < field.size(); ++i) {
            auto& flame       = field[i];
            const float phase = seconds * 3 + float(i - static_draws) * 2.3f;
            flame.yaw         = phase;
            flame.scale.y     = 1 + .13f * std::sin(4 * phase) + .08f * std::sin(7 * phase);
        }
    }

    engine::InstanceScene scene(
        std::span<const engine::Instance> units,
        engine::Submission submission = engine::Submission::Instanced) const {
        return {models, units, poses, joints, submission, walls};
    }
};
}  // namespace battlefield
