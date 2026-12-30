#include "playback.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "siege/breach.h"
#ifdef BATTLEFIELD_ANIMATION
#include "assets/animation.h"
#endif

namespace battlefield {
using namespace engine;
namespace {
#ifndef BATTLEFIELD_ANIMATION
// Torso, helmet, shoulder/elbow pairs and hip/knee pairs, in mesh joint order.
constexpr std::array<int, joints> parents{-1, 0, 0, 2, 0, 4, 0, 6, 0, 8};
constexpr std::array<float, joints> pivots{0,    1.32f, 1.19f, .96f, 1.19f,
                                           .96f, .68f,  .34f,  .68f, .34f};

struct GaitKey {
    float lift;
    std::array<float, joints> angles;
};
GaitKey gait_key(bool idle, unsigned frame) {
    const float wave = std::sin(2 * std::numbers::pi_v<float> * (frame % frames) / frames);
    const float arm = wave * (idle ? .025f : .19f), elbow = .035f * wave;
    const float thigh = idle ? 0 : wave * .43f;
    return {idle ? .008f * wave : .023f * std::abs(wave),
            {0, wave * (idle ? .045f : .06f), -arm, elbow, arm, elbow, thigh, std::max(0.f, -thigh),
             -thigh, std::max(0.f, thigh)}};
}

// Keep the dependency-free playback build able to display the same gait.
Mat4 product(const Mat4& a, const Mat4& b) {
    Mat4 result{};
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            for (int k = 0; k < 4; ++k)
                result[4 * j + i] += a[4 * k + i] * b[4 * j + k];
    return result;
}

// Rotation in bind space about a joint on the X axis, followed by its parent.
Mat4 swing(const Mat4& parent, float height, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return product(parent,
                   {1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, height * (1 - c), -height * s, 1});
}
#endif

using Players = std::span<const siege::Player>;
void writeInstances(Players a, Players b, Players from, Players to, double tick, float alpha,
                    std::span<Instance> output) {
    for (unsigned i = 0; i < output.size(); ++i) {
        const float x   = std::lerp(float(a[i].x), float(b[i].x), alpha) * .001f;
        const float z   = std::lerp(float(a[i].z), float(b[i].z), alpha) * .001f;
        const auto dx   = int64_t(to[i].x) - from[i].x;
        const auto dz   = int64_t(to[i].z) - from[i].z;
        const bool idle = !dx && !dz;
        const auto team = i % 2;
        const float yaw =
            idle ? team * std::numbers::pi_v<float> : std::atan2(float(dx), float(dz));
        const auto phase = uint64_t(tick * frames * (idle ? .47 : 1.63) / siege::tick_rate);
        const auto pose  = uint32_t((phase + i * 13u) % frames) + (idle ? frames : 0);
        output[i]        = {{x, 0, z},        yaw, team, pose, .94f + .012f * ((i * 7u) % 11u),
                            ObjectId{a[i].id}};
    }
}
}  // namespace

bool interpolate(const siege::Snapshot& previous, const siege::Snapshot& current, double alpha,
                 std::span<Instance> output) {
    if (!(alpha >= 0 && alpha <= 1) || current.tick <= previous.tick ||
        current.tick - previous.tick != 1 || output.empty() || output.size() > siege::max_players ||
        previous.players.size() != output.size() || current.players.size() != output.size())
        return false;
    for (size_t i = 0; i < output.size(); ++i)
        if (previous.players[i].id != i + 1 || current.players[i].id != i + 1) return false;

    writeInstances(previous.players, current.players, previous.players, current.players,
                   double(previous.tick) + alpha, float(alpha), output);
    return true;
}

void still(const siege::Snapshot& state, std::span<Instance> output) {
    if (state.players.size() != output.size()) throw std::invalid_argument("invalid roster size");
    const auto& p = state.players;
    writeInstances(p, p, p, p, double(state.tick), 0, output);
}

std::vector<Mat4> gait() {
    // Bake once. Each soldier selects a pose index, with no per-soldier sampling.
    std::vector<Mat4> palette(2 * frames * joints);
#ifdef BATTLEFIELD_ANIMATION
    const auto rig =
        assets::load_rig(assets::Catalog(BATTLEFIELD_CONTENT_ROOT), "battlefield/footman.gltf");
    if (rig.skeleton.palette_size() != joints)
        throw std::runtime_error("unexpected infantry palette size");
#endif
    for (bool idle : {false, true}) {
#ifdef BATTLEFIELD_ANIMATION
        const auto& clip = rig.clip(idle ? "idle" : "walk");
        animation::Sampler sampler(clip);
#endif
        for (unsigned frame = 0; frame < frames; ++frame) {
            auto pose = std::span(palette).subspan(((idle ? frames : 0) + frame) * joints, joints);
#ifdef BATTLEFIELD_ANIMATION
            sampler.sample(clip.duration() * float(frame) / frames, pose);
#else
            const auto key = gait_key(idle, frame);
            pose[0]        = model_matrix({0, key.lift, 0}, {1, 1, 1}, 0);
            for (unsigned i = 1; i < joints; ++i)
                pose[i] = swing(pose[parents[i]], pivots[i], key.angles[i]);
#endif
        }
    }
    return palette;
}

// Bake two short actions in the same bind space as the infantry rig. The sword
// and shield inherit the shoulder pivot, including in the shadow pass.
void add_actions(std::vector<engine::Mat4>& palette) {
    constexpr float pi = std::numbers::pi_v<float>;
    for (unsigned action : {0u, 1u}) {
        for (unsigned frame = 0; frame < frames; ++frame) {
            const float t = float(frame) / (frames - 1);
            for (unsigned joint = 0; joint < joints; ++joint) {
                float angle = 0, height = 0, lift = 0, offset = 0;
                if (action == 0) {
                    const float strike = std::pow(1 - t, 2.f);
                    if (joint == 4 || joint == 5) angle = -1.72f * strike;
                    if (joint == 2 || joint == 3) angle = -.57f * strike;
                    height = 1.19f;
                } else {
                    // Fall backwards, keeping the center of the body over its
                    // collision square and the armor just above the ground.
                    const float ease = t * t * (3 - 2 * t);
                    angle            = -pi * .5f * ease;
                    lift             = .23f * ease;
                    offset           = .78f * ease;
                }
                const float c = std::cos(angle), s = std::sin(angle);
                palette.push_back({1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, lift + height * (1 - c),
                                   offset - height * s, 1});
            }
        }
    }
}

Recording::Recording(unsigned count, unsigned ticks, unsigned seed)
    : Recording(count, ticks, seed, nullptr) {}
Recording::Recording(siege::Replay& replay)
    : Recording(replay.players(), replay.ticks(), replay.seed(), &replay) {}
Recording::Recording(unsigned count, unsigned ticks, unsigned seed, siege::Replay* replay)
    : count_(count), ticks_(ticks), seed_(seed) {
    siege::World world(count);
    siege::Breach agents(seed);
    if (!ticks || uint64_t(count) * (uint64_t(ticks) + 1) > (512u << 20) / sizeof(siege::Player))
        throw std::runtime_error("expected at least one tick and at most 512 MiB of snapshots");
    samples_.reserve(size_t(count) * (ticks + 1));
    auto save = [&] {
        const auto players = world.players();
        samples_.insert(samples_.end(), players.begin(), players.end());
    };
    save();
    while (world.tick() < ticks) {
        if (replay)
            replay->advance(world);
        else if (!world.step(agents.commands(world)))
            throw std::runtime_error("invalid input");
        save();
    }
    checksum_ = world.checksum();
}

void Recording::sample(double seconds, std::span<Instance> output) const {
    if (output.size() != count_ || !std::isfinite(seconds))
        throw std::invalid_argument("invalid sampling time or population");
    const double tick  = std::clamp(seconds * siege::tick_rate, 0., double(ticks_));
    const unsigned low = std::min(unsigned(tick), ticks_ - 1);
    const auto alpha   = float(tick - low);
    const auto* a      = samples_.data() + size_t(low) * count_;
    const auto* b      = a + count_;
    // Only offline replay has future ticks for smoothing the facing direction.
    const auto* from = samples_.data() + size_t(low > 3 ? low - 3 : 0) * count_;
    const auto* to   = samples_.data() + size_t(std::min(ticks_, low + 4)) * count_;
    writeInstances({a, count_}, {b, count_}, {from, count_}, {to, count_}, tick, alpha, output);
}
}  // namespace battlefield
