#pragma once
#include "vulkan/resources.h"

namespace gpu {
// One stream per frame slot. All slots use the same compute pipeline and binding layout.
class Instancing {
public:
    struct Pipeline {
        VkDescriptorSetLayout layout{};
        VkPipelineLayout computeLayout{};
        VkPipeline handle{};
        VkResult init(VkDevice device);
        void clear(VkDevice device);
    };
    VkDescriptorSet set{}, motionSet{};
    Buffer motion;
    VkResult prepareMotion(Resources& resources, std::span<const MotionWord> words);
    VkResult init(Resources& resources, const Pipeline& pipeline);
    void clear(VkDevice device);
    VkResult collect(VkDevice device, engine::profile::Frame& frame);
    const Buffer& actors() const { return buffers_[population]; }
    const Buffer& palette() const { return buffers_[poses]; }
    VkResult prepareActors(Resources& resources, const engine::InstanceScene& scene);
    VkResult prepare(Resources& resources, const engine::InstanceScene& scene,
                     const engine::Camera& camera, const engine::Frustum& frustum,
                     uint32_t shadowPasses, bool reference = false);
    uint32_t completedCount(uint32_t slot) const { return commands_[slot].args.instanceCount; }
    void setDrawCount(uint32_t count) { stats_.draws = count; }
    void dispatch(VkCommandBuffer cmd) const;
    // Only expose streams read or written by this submission.
    struct Streams {
        const Buffer *items{}, *ids{}, *palette{}, *commands{}, *volumes{}, *modelIds{};
    };
    Streams streams() const {
        if (!modelCount_) return {};
        return {&buffers_[population],
                &buffers_[indices],
                joints_ ? &buffers_[poses] : nullptr,
                indirect_ ? &buffers_[arguments] : nullptr,
                compute_ ? &buffers_[bounds] : nullptr,
                &buffers_[identities]};
    }

    template <class Emit>
    void draw(bool shadow, Emit emit, bool reverse = false) const {
        const uint32_t first = shadow ? modelCount_ * 2 : 0;
        const uint32_t end   = shadow ? modelCount_ * 3 : modelCount_ * 2;
        for (uint32_t i = first; i < end; ++i) {
            const uint32_t slot = reverse ? end - 1 - i + first : i;
            const auto& command = commands_[slot];
            if (!command.args.instanceCount && (shadow || !compute_)) continue;
            const auto& model = models_[shadow ? slot - first : slot / 2];
            Batch batch{command.args.instanceCount, command.base, joints_, true, individual_};
            batch.selector = slot;
            if (indirect_ && !shadow) {
                batch.indirect = buffers_[arguments].handle;
                batch.offset   = slot * sizeof(Command);
            }
            emit(shadow || slot % 2 ? model.far_mesh : model.near_mesh, batch);
        }
    }

private:
    enum Slot { population, indices, poses, arguments, bounds, identities, slots };
    struct Command {
        VkDrawIndexedIndirectCommand args;
        uint32_t base;
    };
    struct View {
        engine::Frustum frustum;
        engine::Vec3 eye;
        float pad;
        uint32_t count, models, occluders, unused;
    };
    static_assert(sizeof(View) == 128 && sizeof(Command) == 24 && sizeof(engine::Instance) == 32);
    VkResult reserve(Resources& resources, Slot slot, size_t bytes);
    VkDescriptorPool pool_{};
    const Pipeline* pipeline_{};
    std::array<Buffer, slots> buffers_;
    std::array<size_t, slots> capacity_{};
    std::vector<engine::InstanceModel> models_;
    std::vector<Command> commands_;
    std::vector<uint32_t> counts_, ids_;
    std::vector<std::array<float, 4>> bounds_;
    std::vector<engine::Mat4> palette_;
    std::vector<std::array<uint32_t, 2>> modelIds_;
    std::optional<View> view_;
    engine::profile::InstanceStats stats_{};
    uint32_t modelCount_ = 0, joints_ = 0;
    bool compute_ = false, individual_ = false, indirect_ = false;
};
}  // namespace gpu
