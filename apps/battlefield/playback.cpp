#include "playback.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "siege/breach.h"

namespace battlefield {
using namespace engine;
namespace {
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
        output[i]        = {{x, 0, z}, yaw, team, pose, .94f + .012f * ((i * 7u) % 11u)};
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
    // Each shared clip has the same hierarchy: torso, helmet, two shoulder/elbow
    // chains and two hip/knee chains. All meshes reference this same joint order.
    std::vector<Mat4> palette;
    for (bool idle : {false, true}) {
        for (unsigned frame = 0; frame < frames; ++frame) {
            float wave = std::sin(2 * std::numbers::pi_v<float> * frame / frames);
            const auto root =
                model_matrix({0, idle ? .008f * wave : .023f * std::abs(wave), 0}, {1, 1, 1}, 0);
            palette.push_back(root);
            palette.push_back(swing(root, 1.32f, wave * (idle ? .045f : .06f)));
            for (float side : {-1.f, 1.f}) {
                auto arm = swing(root, 1.19f, side * wave * (idle ? .025f : .19f));
                palette.push_back(arm);
                palette.push_back(swing(arm, .96f, .035f * wave));
            }
            for (float side : {-1.f, 1.f}) {
                auto thigh = swing(root, .68f, idle ? 0 : -side * wave * .43f);
                palette.push_back(thigh);
                palette.push_back(swing(thigh, .34f, idle ? 0 : .43f * std::max(0.f, side * wave)));
            }
        }
    }
    return palette;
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
