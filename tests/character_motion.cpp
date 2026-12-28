#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "assets/animation.h"
#include "engine/physics.h"

namespace {
using namespace engine;
using namespace engine::physics;

void check_pose(const std::vector<Mat4>& pose, const std::vector<Mat4>& expected,
                const char* reason) {
    for (std::size_t joint = 0; joint < pose.size(); ++joint)
        for (std::size_t element = 0; element < pose[joint].size(); ++element)
            if (!(std::abs(pose[joint][element] - expected[joint][element]) < .002f))
                throw std::runtime_error(reason);
}
}  // namespace

int main() try {
    World world;
    (void)world.create(Box{{10, .5f, 10}}, {.motion = Motion::fixed, .pose = {{0, -.5f, 0}}});
    (void)world.create(Box{{.5f, 2, 5}}, {.motion = Motion::fixed, .pose = {{2.5f, 1, 0}}});
    const auto hero = world.create_character();

    const auto rig   = assets::load_rig(assets::Catalog(ASSET_DIR), "battlefield/footman.gltf");
    const auto& idle = rig.clip("idle");
    const auto& walk = rig.clip("walk");
    animation::LocomotionSampler locomotion(idle, walk, 1.5f);
    animation::Sampler resting(idle), moving(walk);
    std::vector<Mat4> pose(rig.skeleton.palette_size()), expected(pose.size());

    // Hold forward into a wall, then slide along it. Only resolved XZ speed drives the pose.
    world.set_desired_velocity(hero, {2, 0, 0});
    for (int tick = 1; tick <= 150; ++tick) {
        if (tick == 121) world.set_desired_velocity(hero, {2, 0, -2});
        world.step();
        const auto state    = world.character_state(hero).value();
        const float speed   = std::hypot(state.velocity.x, state.velocity.z);
        const float seconds = float(tick) / 60;
        locomotion.sample(speed, seconds, pose);
        if (tick >= 65 && tick <= 120) {
            if (speed > .001f || !state.grounded)
                throw std::runtime_error("Character did not stop");
            resting.sample(std::fmod(seconds, idle.duration()), expected);
            check_pose(pose, expected, "Walking against a wall");
        } else if ((tick >= 15 && tick <= 40) || tick >= 125) {
            if (speed < 1.5f || !state.grounded) throw std::runtime_error("Character did not move");
            moving.sample(std::fmod(seconds, walk.duration()), expected);
            check_pose(pose, expected, "Expected a walking pose while moving");
        }
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
