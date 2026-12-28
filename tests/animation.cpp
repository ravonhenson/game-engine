#include "engine/animation.h"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

namespace {
using namespace engine;
using namespace engine::animation;
bool close(float a, float b) {
    return std::abs(a - b) < .002f;
}
bool invalid(auto f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

Clip make_clip() {
    // Joint 2 is a sibling of 1, joint 3 is a child of 1. Depth-first order is 0,1,3,2.
    std::array<Joint, 4> joints{};
    joints[1] = {0, {.translation = {0, 1, 0}}};
    joints[2] = {0, {.translation = {0, 0, 2}}};
    joints[3] = {1, {.translation = {0, 1, 0}}};
    Skeleton skeleton(joints);
    std::array<Track, 4> tracks;
    tracks[0]    = {{0, {}}, {2, {.translation = {4, 0, 0}}}};
    const auto s = std::sqrt(.5f);
    tracks[1]    = {{0, joints[1].rest}, {2, {.translation = {0, 1, 0}, .rotation = {0, 0, s, s}}}};
    return Clip(skeleton, 2, tracks);
}
}  // namespace

int main() {
    auto clip = make_clip();
    CHECK(clip.duration() == 2 && clip.joint_count() == 4);
    Sampler player(clip), preview(clip);
    std::array<Mat4, 4> pose;
    player.sample(-1, pose);
    const auto identity = model_matrix({}, {1, 1, 1}, 0);
    for (const auto& m : pose)
        for (unsigned i = 0; i < 16; ++i)
            CHECK(close(m[i], identity[i]));

    player.sample(3, pose);
    CHECK(close(pose[0][12], 4));
    // Rotation around (0,1,0) followed by the root's translation.
    CHECK(close(pose[1][0], 0) && close(pose[1][1], 1));
    CHECK(close(pose[1][12], 5) && close(pose[1][13], 1));
    CHECK(close(pose[3][12], 5) && close(pose[3][13], 1));
    CHECK(close(pose[2][12], 4) && close(pose[2][13], 0) && close(pose[2][0], 1));
    preview.sample(.5f, pose);
    CHECK(close(pose[0][12], 1));
    player.sample(1, pose);
    CHECK(close(pose[0][12], 2) && close(pose[1][0], std::sqrt(.5f)));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(invalid([&] { player.sample(nan, pose); }));
    CHECK(invalid([&] { player.sample(0, std::span(pose).first(3)); }));
    std::array<Joint, 1> joints{};
    Skeleton skeleton(joints);
    std::array<Track, 1> tracks;
    CHECK(invalid([&] { Clip(skeleton, 0, tracks); }));
    CHECK(invalid([&] { Clip(skeleton, 1, {}); }));
    tracks[0] = {{0, {.translation = {70000, 0, 0}}}};
    CHECK(invalid([&] { Clip(skeleton, 1, tracks); }));
    for (float time : {-.1f, 0.f, 2.f, nan}) {
        tracks[0] = {{0, {}}, {time, {}}};
        CHECK(invalid([&] { Clip(skeleton, 1, tracks); }));
    }
    joints[0].parent = 0;
    CHECK(invalid([&] { Skeleton{joints}; }));
    joints[0].parent          = -1;
    joints[0].rest.rotation.w = 0;
    CHECK(invalid([&] { Skeleton{joints}; }));
    joints[0].rest = {.scale = {1, 0, 1}};
    CHECK(invalid([&] { Skeleton{joints}; }));
}
