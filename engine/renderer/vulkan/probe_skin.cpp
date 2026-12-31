#include <algorithm>
#include <cmath>
#include <cstddef>

#include "vulkan/check.h"
#include "vulkan/ray_queries.h"

namespace gpu {
VkResult RayFrame::prepareSkin(Resources& r, std::span<Source> sources,
                               const engine::InstanceScene& scene) {
    skinJobs_.clear();
    posed_.resize(stats.posed_meshes);
    if (posed_.empty()) {
        positions.reset();
        return VK_SUCCESS;
    }
    static_assert(sizeof(assets::Vertex) == 76 && offsetof(assets::Vertex, joints) == 48 &&
                  offsetof(assets::Vertex, weights) == 56 && sizeof(engine::Vec3) == 12);
    if (!scene.joints || scene.poses.size() % scene.joints) return VK_ERROR_INITIALIZATION_FAILED;
    VkDeviceSize bytes = 0;
    for (auto& src : sources) {
        if (!src.animated()) continue;
        if (src.pose >= scene.poses.size() / scene.joints || src.mesh->maxJoint >= scene.joints)
            return VK_ERROR_INITIALIZATION_FAILED;
        src.vertexBase = uint32_t(bytes / sizeof(engine::Vec3));
        bytes += VkDeviceSize(src.mesh->vertexCount) * sizeof(engine::Vec3);
        if (bytes > r.maxStorageBytes) return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    if (positions.capacity < bytes) {
        Buffer next;
        VK_TRY(r.makeStorage(
            next, bytes,
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR));
        positions.swap(next);
        // Every cached set of positions was in the replaced buffer.
        for (auto& pose : posed_)
            pose.matrices.clear();
    }
    parameters_.positions = positions.address();
    const auto stride     = sizeof(engine::Vec3);
    size_t index          = 0;
    for (auto& src : sources) {
        if (!src.animated()) continue;
        auto& entry      = posed_[index++];
        const auto& mesh = *src.mesh;
        src.cache        = &entry.target;
        if (entry.id != mesh.geometry_id || entry.revision != mesh.revision) {
            entry = {mesh.geometry_id, mesh.revision};
        }
        const auto first = size_t(src.pose) * scene.joints;
        const auto pose  = scene.poses.subspan(first, scene.joints);
        if (entry.target && entry.target->ready && entry.vertexBase == src.vertexBase &&
            std::ranges::equal(pose, entry.matrices))
            continue;
        for (const auto& joint : pose)
            for (float x : joint)
                if (!std::isfinite(x)) return VK_ERROR_INITIALIZATION_FAILED;
        // Do not reuse an unsubmitted skin dispatch on the retry path.
        if (entry.target) entry.target->ready = false;
        entry.matrices.assign(pose.begin(), pose.end());
        entry.vertexBase = src.vertexBase;
        skinJobs_.push_back({mesh.page->rayAddress + mesh.range->start,
                             first * sizeof(engine::Mat4),
                             parameters_.positions + src.vertexBase * stride, mesh.vertexCount});
        stats.skinned_vertices += mesh.vertexCount;
    }
    return VK_SUCCESS;
}

void RayFrame::recordSkin(VkCommandBuffer cmd, const Buffer& palette) const {
    static_assert(sizeof(SkinJob) == 32 && offsetof(SkinJob, count) == 24);
    const auto base = palette.address();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_.skin);
    for (auto job : skinJobs_) {
        job.palette += base;
        vkCmdPushConstants(cmd, pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(job),
                           &job);
        const auto groups = (job.count + 63u) / 64u;
        const auto rows   = (groups + 65534u) / 65535u;
        vkCmdDispatch(cmd, (groups + rows - 1) / rows, rows, 1);
    }
}
}  // namespace gpu
