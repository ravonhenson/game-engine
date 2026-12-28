#include <array>
#include <iostream>

#include "assets/animation.h"
#include "engine/engine.h"
#include "platform/platform.h"

#define CHECK(...)                                                               \
    do {                                                                         \
        if (!(__VA_ARGS__)) {                                                    \
            std::cerr << "skinning line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                            \
        }                                                                        \
    } while (false)

int main() {
    @autoreleasepool {
        using namespace engine;
        Engine app;
        CHECK(app.open(400, 280, "Skin and shadow"));
        const auto mesh  = app.load_mesh(FIXTURE_DIR "skinning.gltf");
        const auto floor = app.load_mesh(ASSET_DIR "block.gltf");
        const auto stone = app.load_texture(ASSET_DIR "stone.png");
        CHECK(mesh.id && floor.id && stone.id);
        const Draw ground{floor, {stone, {.85f, .9f, 1.f}}, {0, -.05f, 0}, {8, .1f, 8}};
        const Draw part{mesh, {stone, {1.f, .2f, .1f}}, {}};
        std::array models{InstanceModel{part, part, .75f, 2, 10}};
        std::array units{Instance{}};
        const auto rig = assets::load_rig(assets::Catalog(FIXTURE_DIR), "skinning.gltf");
        animation::Sampler sampler(rig.clip("move"));
        std::array<Mat4, 4> pose;
        sampler.sample(1, pose);
        InstanceScene scene{models, units, pose, 4};
        Lighting light{.sun_direction = {-1, 1, 1}, .shadow_extent = 4};
        const Camera camera{{0, 1.85f, 3.4f}, 0, -.32f};
        auto render = [&](const char* file, platform::Pixels& output) {
            return app.render(camera, {&ground, 1}, {}, light, file, scene) &&
                   platform::load_image(file, output);
        };
        // Only the fourth slot requires the fourth matrix. Reject it before submission.
        scene.poses  = std::span(pose).first(3);
        scene.joints = 3;
        CHECK(!app.render(camera, {&ground, 1}, {}, light, nullptr, scene));
        scene.poses  = pose;
        scene.joints = 4;
        platform::Pixels animated, exact, reference, rest, unshadowed;
        CHECK(render("skinned.png", animated));
        // Isolate the GPU calculation from ozz's lossy quaternion compression.
        pose.fill(model_matrix(Transform{}));
        pose[3][12] = 1.25f;
        CHECK(render("weighted.png", exact));
        // Three identity joints plus 40% of a 1.25 m translation.
        scene.poses         = {};
        scene.joints        = 0;
        units[0].position.x = .5f;
        CHECK(render("translated.png", reference));
        CHECK(exact.rgba == reference.rgba);
        units[0].position.x = 0;
        CHECK(render("rest.png", rest));
        CHECK(rest.rgba != reference.rgba);
        // Compare the imported clip's image error to the full movement signal.
        auto error = [&](const platform::Pixels& frame) {
            uint64_t sum = 0;
            for (size_t i = 0; i < reference.rgba.size(); ++i)
                sum += std::abs(int(frame.rgba[i]) - int(reference.rgba[i]));
            return sum;
        };
        CHECK(error(animated) * 100 < error(rest));
        units[0].position.x = .5f;
        light.shadows       = false;
        CHECK(render("unshadowed.png", unshadowed));
        CHECK(unshadowed.rgba != reference.rgba);
        return 0;
    }
}
