#include "engine/animation.h"

#include <ozz/animation/offline/animation_builder.h>
#include <ozz/animation/offline/raw_animation.h>
#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/blending_job.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/maths/soa_transform.h>

#include <algorithm>
#include <optional>
#include <stdexcept>

namespace engine::animation {
namespace {
namespace offline = ozz::animation::offline;
namespace runtime = ozz::animation;
using Matrix      = ozz::math::Float4x4;

Matrix load_matrix(const Mat4& values) {
    Matrix m;
    for (unsigned i = 0; i < 4; ++i)
        m.cols[i] = ozz::math::simd_float4::LoadPtrU(values.data() + 4 * i);
    return m;
}

ozz::math::Transform convert(const Transform& t) {
    const auto [p, q, s] = t;
    // ozz compresses translation and scale keys as binary16. Reject values that
    // would become infinite or collapse a scale axis to zero when packed.
    constexpr float max_half = 65504.f, min_scale = 0x1p-24f;
    if (!is_finite(p) || !is_unit(q) || !is_finite(s) ||
        std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z), s.x, s.y, s.z}) > max_half ||
        std::min({s.x, s.y, s.z}) < min_scale)
        throw std::invalid_argument("invalid local joint transform");
    return {{p.x, p.y, p.z}, {q.x, q.y, q.z, q.w}, {s.x, s.y, s.z}};
}

void model_matrices(const runtime::Skeleton& skeleton,
                    ozz::span<const ozz::math::SoaTransform> locals, std::vector<Matrix>& output) {
    runtime::LocalToModelJob job;
    job.skeleton = &skeleton;
    job.input    = locals;
    job.output   = ozz::make_span(output);
    if (!job.Run()) throw std::runtime_error("joint hierarchy evaluation failed");
}
}  // namespace

Transform decompose(const Mat4& matrix) {
    ozz::math::Transform local;
    if (!std::ranges::all_of(matrix, [](float v) { return std::isfinite(v); }) ||
        !ozz::math::ToAffine(load_matrix(matrix), &local))
        throw std::invalid_argument("invalid joint matrix");
    const auto& p = local.translation;
    const auto& q = local.rotation;
    const auto& s = local.scale;
    Transform result{{p.x, p.y, p.z}, {q.x, q.y, q.z, q.w}, {s.x, s.y, s.z}};
    const auto reconstructed = model_matrix(result);
    for (size_t i = 0; i < 16; ++i)
        if (!(std::abs(reconstructed[i] - matrix[i]) <=
              .0001f * std::max(1.f, std::abs(matrix[i]))))
            throw std::invalid_argument("joint matrix contains shear or perspective");
    return result;
}

struct Skeleton::Data {
    ozz::unique_ptr<runtime::Skeleton> rig;
    std::vector<Joint> joints;
    std::vector<std::size_t> order;
    std::vector<std::size_t> palette_to_model;
    std::vector<Matrix> inverse_bind;

    void write_palette(ozz::span<const ozz::math::SoaTransform> locals, std::vector<Matrix>& models,
                       std::span<Mat4> palette) const {
        if (palette.size() != inverse_bind.size())
            throw std::invalid_argument("invalid palette size");
        model_matrices(*rig, locals, models);
        for (std::size_t i = 0; i < palette.size(); ++i) {
            const auto skin = models[palette_to_model[i]] * inverse_bind[i];
            for (unsigned col = 0; col < 4; ++col)
                ozz::math::StorePtrU(skin.cols[col], palette[i].data() + 4 * col);
        }
    }
};

Skeleton::Skeleton(std::span<const Joint> joints, std::span<const SkinJoint> skin) {
    const auto n = joints.size();
    if (!n || n > runtime::Skeleton::kMaxJoints) throw std::invalid_argument("invalid joint count");
    auto data = std::make_shared<Data>();
    data->joints.assign(joints.begin(), joints.end());
    std::vector<std::vector<std::size_t>> children(n + 1);
    for (std::size_t i = 0; i < n; ++i) {
        const int p = joints[i].parent;
        if (p < -1 || p >= static_cast<int>(i)) throw std::invalid_argument("invalid joint parent");
        children[p + 1].push_back(i);
    }

    // Ozz flattens hierarchies depth first. Track the permutation in both directions
    // so mesh joint indices survive authoring tools that use another order.
    offline::RawSkeleton raw;
    auto append = [&](auto&& self, std::size_t parent, auto& siblings) -> void {
        for (const auto i : children[parent]) {
            data->order.push_back(i);
            auto& joint     = siblings.emplace_back();
            joint.transform = convert(joints[i].rest);
            self(self, i + 1, joint.children);
        }
    };
    append(append, 0, raw.roots);
    data->rig = offline::SkeletonBuilder{}(raw);
    if (!data->rig) throw std::invalid_argument("skeleton build failed");
    std::vector<std::size_t> model(n);
    for (std::size_t i = 0; i < n; ++i)
        model[data->order[i]] = i;
    if (skin.empty()) {
        data->palette_to_model = model;
        std::vector<Matrix> rest(n);
        model_matrices(*data->rig, data->rig->joint_rest_poses(), rest);
        for (auto i : model) {
            ozz::math::SimdInt4 valid;
            data->inverse_bind.push_back(ozz::math::Invert(rest[i], &valid));
            if (!ozz::math::AreAllTrue1(valid)) throw std::invalid_argument("singular bind pose");
        }
    } else {
        std::vector<bool> seen(n);
        for (const auto& [joint, bind] : skin) {
            if (joint >= n || seen[joint] ||
                !std::ranges::all_of(bind, [](float f) { return std::isfinite(f); }) ||
                bind[3] != 0 || bind[7] != 0 || bind[11] != 0 || bind[15] != 1)
                throw std::invalid_argument("invalid skin binding");
            seen[joint]       = true;
            const auto matrix = load_matrix(bind);
            ozz::math::SimdInt4 valid;
            (void)ozz::math::Invert(matrix, &valid);
            if (!ozz::math::AreAllTrue1(valid))
                throw std::invalid_argument("singular inverse bind");
            data->palette_to_model.push_back(model[joint]);
            data->inverse_bind.push_back(matrix);
        }
    }
    data_ = std::move(data);
}

std::size_t Skeleton::joint_count() const {
    return data_->joints.size();
}
std::size_t Skeleton::palette_size() const {
    return data_->inverse_bind.size();
}

struct Clip::Data {
    std::shared_ptr<const Skeleton::Data> skeleton;
    ozz::unique_ptr<runtime::Animation> animation;
};

Clip::Clip(const Skeleton& skeleton, float duration_seconds, std::span<const Track> tracks) {
    if (!(duration_seconds > 0) || !std::isnormal(duration_seconds) ||
        tracks.size() != skeleton.joint_count())
        throw std::invalid_argument("invalid clip duration or track count");
    auto data      = std::make_shared<Data>();
    data->skeleton = skeleton.data_;
    offline::RawAnimation raw;
    raw.duration = duration_seconds;
    for (auto i : data->skeleton->order) {
        auto& track = raw.tracks.emplace_back();
        auto key    = [&](float time, const Transform& local) {
            const auto value = convert(local);
            track.translations.push_back({time, value.translation});
            track.rotations.push_back({time, value.rotation});
            track.scales.push_back({time, value.scale});
        };
        if (tracks[i].empty()) key(0, data->skeleton->joints[i].rest);
        float previous = -1;
        for (const auto& k : tracks[i]) {
            if (!(k.seconds >= 0 && k.seconds <= raw.duration && k.seconds > previous))
                throw std::invalid_argument("invalid keyframe time");
            key(k.seconds, k.local);
            previous = k.seconds;
        }
    }
    data->animation = offline::AnimationBuilder{}(raw);
    if (!data->animation) throw std::invalid_argument("clip build failed");
    data_ = std::move(data);
}
float Clip::duration() const {
    return data_->animation->duration();
}
std::size_t Clip::joint_count() const {
    return data_->skeleton->joints.size();
}
std::size_t Clip::palette_size() const {
    return data_->skeleton->inverse_bind.size();
}

struct Clip::Player {
    explicit Player(const Clip& source)
        : clip(source.data_),
          context(static_cast<int>(source.joint_count())),
          locals(clip->skeleton->rig->num_soa_joints()) {}
    std::shared_ptr<const Clip::Data> clip;
    runtime::SamplingJob::Context context;
    std::vector<ozz::math::SoaTransform> locals;

    ozz::span<const ozz::math::SoaTransform> sample(float seconds) {
        runtime::SamplingJob job;
        job.animation = clip->animation.get();
        job.context   = &context;
        job.ratio     = std::clamp(seconds / job.animation->duration(), 0.f, 1.f);
        job.output    = ozz::make_span(locals);
        if (!job.Run()) throw std::runtime_error("animation sampling failed");
        return job.output;
    }

    ozz::span<const ozz::math::SoaTransform> loop(double seconds) {
        return sample(static_cast<float>(std::fmod(seconds, clip->animation->duration())));
    }
};

struct Sampler::State {
    explicit State(const Clip& source) : player(source), models(source.joint_count()) {}
    Clip::Player player;
    std::vector<Matrix> models;
};
Sampler::Sampler(const Clip& clip) : state_(std::make_unique<State>(clip)) {}
Sampler::~Sampler() = default;
void Sampler::sample(float seconds, std::span<Mat4> palette) {
    if (!std::isfinite(seconds)) throw std::invalid_argument("invalid sample time");
    auto& player = state_->player;
    player.clip->skeleton->write_palette(player.sample(seconds), state_->models, palette);
}

struct LocomotionSampler::State {
    State(const Clip& idle, const Clip& walk, float walk_mps)
        : idle(idle),
          walk(walk),
          walk_mps(walk_mps),
          blended(this->idle.locals.size()),
          models(idle.joint_count()) {}
    Clip::Player idle, walk;
    std::optional<Clip::Player> run;
    float walk_mps, run_mps{};
    std::vector<ozz::math::SoaTransform> blended;
    std::vector<Matrix> models;

    ozz::span<const ozz::math::SoaTransform> blend(Clip::Player& a, Clip::Player& b, float weight,
                                                   double seconds) {
        if (weight <= 0) return a.loop(seconds);
        if (weight >= 1) return b.loop(seconds);
        const runtime::BlendingJob::Layer layers[] = {{1 - weight, a.loop(seconds), {}},
                                                      {weight, b.loop(seconds), {}}};
        runtime::BlendingJob job;
        job.layers    = layers;
        job.rest_pose = idle.clip->skeleton->rig->joint_rest_poses();
        job.output    = ozz::make_span(blended);
        if (!job.Run()) throw std::runtime_error("locomotion blending failed");
        return job.output;
    }
};

LocomotionSampler::LocomotionSampler(const Clip& idle, const Clip& walk, float walk_mps) {
    if (idle.data_->skeleton != walk.data_->skeleton || !std::isfinite(walk_mps) || walk_mps <= 0)
        throw std::invalid_argument("invalid locomotion skeleton or walk speed");
    state_ = std::make_unique<State>(idle, walk, walk_mps);
}
LocomotionSampler::LocomotionSampler(const Clip& idle, const Clip& walk, float walk_mps,
                                     const Clip& run, float run_mps)
    : LocomotionSampler(idle, walk, walk_mps) {
    if (idle.data_->skeleton != run.data_->skeleton || !std::isfinite(run_mps) ||
        run_mps <= walk_mps)
        throw std::invalid_argument("invalid locomotion skeleton or run speed");
    state_->run.emplace(run);
    state_->run_mps = run_mps;
}
LocomotionSampler::~LocomotionSampler() = default;
void LocomotionSampler::sample(float speed_mps, double elapsed_seconds, std::span<Mat4> palette) {
    if (!std::isfinite(speed_mps) || speed_mps < 0 || !std::isfinite(elapsed_seconds) ||
        elapsed_seconds < 0)
        throw std::invalid_argument("invalid locomotion speed or time");
    auto& s = *state_;
    const auto locals =
        s.run && speed_mps > s.walk_mps
            ? s.blend(s.walk, *s.run, (speed_mps - s.walk_mps) / (s.run_mps - s.walk_mps),
                      elapsed_seconds)
            : s.blend(s.idle, s.walk, speed_mps / s.walk_mps, elapsed_seconds);
    s.idle.clip->skeleton->write_palette(locals, s.models, palette);
}
}  // namespace engine::animation
