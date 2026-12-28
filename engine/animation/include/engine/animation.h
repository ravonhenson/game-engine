#pragma once
#include <memory>
#include <span>
#include <vector>

#include "engine/transform.h"

namespace engine::animation {
// Accept affine local matrices that can be represented by this runtime's TRS.
[[nodiscard]] Transform decompose(const Mat4& matrix);

// Parent indices precede children. Non-deforming ancestors can participate too.
struct Joint {
    int parent = -1;
    Transform rest{};
};

// Mesh palette order can differ from hierarchy order. The inverse bind maps
// a vertex from the authored mesh into this joint's local bind space.
struct SkinJoint {
    std::size_t joint;
    Mat4 inverse_bind;
};

struct Keyframe {
    float seconds;
    Transform local;
};
using Track = std::vector<Keyframe>;

class Skeleton {
public:
    // Without explicit skin bindings, derive the inverse of each rest pose.
    explicit Skeleton(std::span<const Joint> joints, std::span<const SkinJoint> skin = {});
    [[nodiscard]] std::size_t joint_count() const;
    [[nodiscard]] std::size_t palette_size() const;

private:
    struct Data;
    std::shared_ptr<const Data> data_;
    friend class Clip;
    friend class Sampler;
};

// One track per joint. An empty track holds that joint's local rest transform.
// Skeletons and clips share immutable data. Authoring arrays may be released.
class Clip {
public:
    Clip(const Skeleton& skeleton, float duration_seconds, std::span<const Track> tracks);
    [[nodiscard]] float duration() const;
    [[nodiscard]] std::size_t joint_count() const;
    [[nodiscard]] std::size_t palette_size() const;

private:
    struct Data;
    struct Player;
    std::shared_ptr<const Data> data_;
    friend class Sampler;
    friend class LocomotionSampler;
};

// One mutable sampling context per independent playhead.
class Sampler {
public:
    explicit Sampler(const Clip& clip);
    ~Sampler();
    // Supply clip.palette_size() matrices. Clamps to the clip endpoints.
    void sample(float seconds, std::span<Mat4> palette);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Clips share one skeleton. Speeds in m/s must satisfy 0 < walk < run.
class LocomotionSampler {
public:
    LocomotionSampler(const Clip& idle, const Clip& walk, float walk_mps);
    LocomotionSampler(const Clip& idle, const Clip& walk, float walk_mps, const Clip& run,
                      float run_mps);
    ~LocomotionSampler();
    // Supply actual horizontal speed after collision and absolute elapsed time.
    // Loop each clip independently. Speeds above the last clip hold its full weight.
    void sample(float speed_mps, double elapsed_seconds, std::span<Mat4> palette);

private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace engine::animation
