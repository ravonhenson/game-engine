#pragma once
#include "vulkan/resources.h"

namespace gpu {
// One frame in flight. All host access happens after the previous submission's fence.
class Instancing {
public:
    VkDescriptorSetLayout layout{};
    VkDescriptorSet set{};
    VkResult init(Resources& resources, VkShaderModule shader);
    void clear(VkDevice device);
    VkResult collect(VkDevice device, engine::profile::Frame& frame);
    VkResult prepare(Resources& resources, const engine::InstanceScene& scene,
                     const engine::Camera& camera, float aspect, bool shadows,
                     uint32_t staticDraws);
    void dispatch(VkCommandBuffer cmd) const;

    template <class Emit>
    void draw(bool shadow, Emit emit) const {
        const uint32_t first = shadow ? modelCount_ * 2 : 0;
        const uint32_t end   = shadow ? modelCount_ * 3 : modelCount_ * 2;
        for (uint32_t slot = first; slot < end; ++slot) {
            const auto& command = commands_[slot];
            if (!command.args.instanceCount && (shadow || !compute_)) continue;
            const auto& model = models_[shadow ? slot - first : slot / 2];
            Batch batch{command.args.instanceCount, command.base, joints_, true, individual_};
            if (indirect_ && !shadow) {
                batch.indirect = buffers_[arguments].handle;
                batch.offset   = slot * sizeof(Command);
            }
            emit(shadow || slot % 2 ? model.far_mesh : model.near_mesh, batch);
        }
    }

private:
    enum Slot { population, indices, poses, arguments, bounds, slots };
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
    VkPipelineLayout computeLayout_{};
    VkPipeline pipeline_{};
    std::array<Buffer, slots> buffers_;
    std::array<size_t, slots> capacity_{};
    std::vector<engine::InstanceModel> models_;
    std::vector<Command> commands_;
    std::vector<uint32_t> counts_, ids_;
    std::vector<std::array<float, 4>> bounds_;
    std::vector<engine::Mat4> palette_;
    std::optional<View> view_;
    engine::profile::InstanceStats stats_{};
    uint32_t modelCount_ = 0, joints_ = 0;
    bool compute_ = false, individual_ = false, indirect_ = false;
};
}  // namespace gpu
