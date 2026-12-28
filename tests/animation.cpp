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

int locomotion_test() {
    std::array<Joint, 2> joints{};
    joints[1].parent = 0;
    Skeleton skeleton(joints);
    // The parent rotates and travels. The child translates and scales in that rotating frame.
    auto gait = [&](float duration, Quaternion rotation, float reach, float scale) {
        std::array<Track, 2> tracks;
        tracks[0] = {{0, {.rotation = rotation}},
                     {duration / 2, {.translation = {scale, 0, 0}, .rotation = rotation}},
                     {duration, {.rotation = rotation}}};
        tracks[1] = {{0, {.translation = {reach, 0, 0}, .scale = {scale, 1, 1}}}};
        return Clip(skeleton, duration, tracks);
    };
    const float s   = std::sqrt(.5f);
    const auto idle = gait(2, {}, 1, 1);
    const auto walk = gait(1, {0, 0, s, s}, 3, 2);
    const auto run  = gait(.5f, {0, 0, 1, 0}, 5, 4);
    LocomotionSampler motion(idle, walk, 2, run, 5);
    using Pose  = std::array<Mat4, 2>;
    auto sample = [&](float speed, double time = .375) {
        Pose pose;
        motion.sample(speed, time, pose);
        return pose;
    };
    auto near = [](const Pose& a, const Pose& b) {
        for (unsigned i = 0; i < a.size(); ++i)
            for (unsigned j = 0; j < 16; ++j)
                if (!close(a[i][j], b[i][j])) return false;
        return true;
    };
    Pose expected;
    Sampler(idle).sample(.375f, expected);
    CHECK(near(sample(0), expected));
    CHECK(near(sample(.0001f), expected));
    CHECK(!near(sample(0, 0), expected));
    Sampler(walk).sample(.375f, expected);
    for (float speed : {1.9999f, 2.f, 2.0001f})
        CHECK(near(sample(speed), expected));
    Sampler(run).sample(.375f, expected);
    for (float speed : {4.9999f, 5.f, 5.0001f, 15.f})
        CHECK(near(sample(speed), expected));

    // Halfway between clips the child lies on the 45 or 135 degree ray.
    // Interpolating matrices or accumulated transforms would shorten the reach.
    const auto slow = sample(1);
    CHECK(close(slow[1][0], 1.5f * s) && close(slow[1][1], 1.5f * s));
    CHECK(close(slow[1][12], .9375f + 2 * s) && close(slow[1][13], 2 * s));
    const auto fast = sample(3.5f);
    CHECK(close(fast[1][0], -3 * s) && close(fast[1][1], 3 * s));
    CHECK(close(fast[1][12], 1.75f - 4 * s) && close(fast[1][13], 4 * s));
    CHECK(near(sample(3.5f), fast));
    CHECK(near(sample(3.5f, 1.375), fast));
    CHECK(near(sample(1, 2.375), slow));
    CHECK(near(sample(1), slow));
    CHECK(near(sample(0, 2), sample(0, 0)));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (float bad : {-1.f, nan, std::numeric_limits<float>::infinity()}) {
        CHECK(invalid([&] { (void)sample(bad); }));
        CHECK(invalid([&] { (void)sample(0, bad); }));
        CHECK(invalid([&] { LocomotionSampler(idle, walk, bad); }));
        CHECK(invalid([&] { LocomotionSampler(idle, walk, 2, run, bad); }));
    }
    CHECK(invalid([&] { motion.sample(1, 0, std::span(expected).first(1)); }));
    CHECK(invalid([&] { LocomotionSampler(idle, walk, 0); }));
    CHECK(invalid([&] { LocomotionSampler(idle, walk, 2, run, 2); }));
    const Clip other(Skeleton(joints), 1, std::array<Track, 2>{});
    CHECK(invalid([&] { LocomotionSampler(idle, other, 2); }));
    CHECK(invalid([&] { LocomotionSampler(idle, walk, 2, other, 5); }));
    return 0;
}
}  // namespace

int main() {
    CHECK(locomotion_test() == 0);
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
