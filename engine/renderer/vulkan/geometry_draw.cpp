#include <algorithm>

#include "vulkan/check.h"
#include "vulkan/geometry.h"

namespace gpu {
uint32_t GeometryFrame::draw(VkCommandBuffer cmd, const Pipelines& pipelines, Pass pass,
                             uint32_t split) const {
    using enum Pass;
    const bool second = occlusion && (pass == scene || pass == motion || pass == transparency);
    const auto& phase = second ? late : early;
    const auto range  = views_[pass == shadow ? 1 + split : 0];
    if (range.first == range.end) return 0;
    const bool reverse = pass == motion;
    const auto args    = phase.args.handle;
    const auto set     = (*sets_)[second].graphics;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 2, 1, &set, 0,
                            nullptr);
    // The compacted ranges contain only dirty faces. The vertex shader
    // indexes the complete face table, including cached maps.
    const auto selector =
        pass == shadow && split >= sunCount_ ? 3u + faceIndices_[split - sunCount_] : split;
    const Object object{.batch = {128u, historyBase_, joints_, selector}};
    vkCmdPushConstants(cmd, pipelines.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(object),
                       &object);
    VkPipeline bound{};
    VkBuffer page{};
    VkDescriptorSet texture{};
    uint32_t calls = 0;
    for (uint32_t i = range.first; i < range.end; ++i) {
        const auto index  = reverse ? range.end - 1 - (i - range.first) : i;
        const auto& task  = tasks_[index];
        const auto& state = task.state;
        VkPipeline pipeline{};
        const auto& indexed = pipelines.indexed;
        switch (pass) {
            case shadow:
                pipeline = state.masked
                               ? (state.indexed ? indexed.maskedShadow : pipelines.maskedShadow)
                               : pipelines.shadow;
                break;
            case scene:
                if (state.indexed) {
                    pipeline = state.blend   ? indexed.blended
                               : reuseDepth_ ? indexed.prepassed
                                             : indexed.surface;
                    break;
                }
                pipeline = state.blend   ? pipelines.effects[state.effect].blended
                           : reuseDepth_ ? pipelines.prepassed
                                         : pipelines.effects[state.effect].surface;
                break;
            case depth:
                if (state.blend || state.custom) continue;
                pipeline = state.masked
                               ? (state.indexed ? indexed.maskedDepth : pipelines.maskedDepth)
                               : pipelines.depth;
                break;
            case motion:
            case motionDepth:
            case transparency:
                if (state.blend != (pass == transparency)) continue;
                if (state.indexed) {
                    pipeline = state.blend           ? indexed.motionBlend
                               : pass == motionDepth ? indexed.motionDepth
                                                     : indexed.motion;
                    break;
                }
                pipeline = state.blend           ? pipelines.motionBlend
                           : pass == motionDepth ? pipelines.motionDepth
                                                 : pipelines.motion;
                break;
        }
        if (pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound = pipeline;
        }
        if (page != state.page) {
            page                          = state.page;
            constexpr VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &page, &offset);
            vkCmdBindIndexBuffer(cmd, page, 0, VK_INDEX_TYPE_UINT32);
        }
        if (state.texture && state.texture != texture) {
            texture = state.texture;
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout,
                                    state.indexed ? 3u : 1u, 1, &texture, 0, nullptr);
        }
        const auto first      = task.first + (reverse ? phase.commands : 0);
        constexpr auto stride = sizeof(VkDrawIndexedIndirectCommand);
        vkCmdDrawIndexedIndirectCount(cmd, args, 4ull * phase.tasks + stride * first, args,
                                      4ull * index, task.count, stride);
        ++calls;
    }
    return calls;
}

// Only profiled frames copy commands. The host consumes these after the
// normal timeline slot wait, never between visibility and drawing.
void GeometryFrame::copyStats(VkCommandBuffer cmd) const {
    const VkBufferCopy a{0, 0, early.bytes()};
    vkCmdCopyBuffer(cmd, early.args.handle, readback.handle, 1, &a);
    if (occlusion) {
        const VkBufferCopy b{0, early.bytes(), late.bytes()};
        vkCmdCopyBuffer(cmd, late.args.handle, readback.handle, 1, &b);
    }
}

void GeometryFrame::direct(Pass pass, uint32_t indices, const Batch& batch, uint32_t split) {
    if (!measured) return;
    auto& counts     = pass == Pass::scene ? stats_.camera
                       : pass == Pass::shadow
                           ? (split >= 3 ? stats_.local_shadows : stats_.shadows[split])
                           : stats_.prepass;
    const auto calls = batch.individual ? batch.count : 1u;
    counts.calls += calls;
    // The original GPU instance path writes instanceCount after recording.
    // Resolve its actual payload only once the slot's commands are available.
    if (batch.indirect && !batch.count) {
        pending_.push_back({batch.selector, indices / 3, pass == Pass::scene});
        return;
    }
    counts.draws += batch.count ? calls : 0u;
    counts.objects += batch.count;
    counts.triangles += uint64_t(indices / 3) * batch.count;
    if (batch.enabled && pass != Pass::shadow && !(batch.selector & 1u))
        counts.detailed += batch.count;
}

VkResult GeometryFrame::collect(VkDevice device, const Instancing& instances,
                                engine::profile::Frame& frame) const {
    if (!measured) return VK_SUCCESS;
    auto& stats = frame.previous_geometry.emplace(stats_);
    if (!enabled) {
        for (const auto& pending : pending_) {
            auto& counts     = pending.camera ? stats.camera : stats.prepass;
            const auto count = instances.completedCount(pending.index);
            if (count) ++counts.draws;
            counts.objects += count;
            if (!(pending.index & 1u)) counts.detailed += count;
            counts.triangles += uint64_t(pending.triangles) * count;
        }
        return VK_SUCCESS;
    }
    void* mapped{};
    VK_TRY(vkMapMemory(device, readback.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    engine::profile::InstanceStats population{stats.instances, 0, 0, drawCount_,
                                              stats.buffer_bytes};
    bool valid       = true;
    auto collectView = [&](uint32_t view, bool second, bool depth,
                           engine::profile::GeometryCounts& counts) {
        const auto& phase = second ? late : early;
        const auto* words = static_cast<const uint32_t*>(mapped) + (second ? early.bytes() / 4 : 0);
        const auto range  = views_[view];
        for (uint32_t i = range.first; i < range.end; ++i) {
            const auto& task = tasks_[i];
            if (depth && (task.state.blend || task.state.custom)) continue;
            ++counts.calls;
            const auto draws = words[i];
            if (draws > task.count) {
                valid = false;
                continue;
            }
            counts.draws += draws;
            for (uint32_t j = 0; j < draws; ++j) {
                const auto* args     = words + phase.tasks + 5 * (task.first + j);
                const auto objects   = args[1];
                const auto triangles = uint64_t(args[0] / 3) * objects;
                counts.objects += objects;
                counts.triangles += triangles;
                if (task.actor && !view) {
                    if (!task.farLod) counts.detailed += objects;
                    if (!depth) population.visible += objects;
                }
                if (view && view <= sunCount_ && frame.previous_shadows) {
                    auto& split = frame.previous_shadows->cascades[view - 1];
                    ++split.draws;
                    split.triangles += triangles;
                    if (task.state.masked) {
                        ++split.masked_draws;
                        split.masked_triangles += triangles;
                    }
                }
            }
        }
    };
    collectView(0, occlusion, false, stats.camera);
    if (prepass_) collectView(0, false, true, stats.prepass);
    for (uint32_t s = 0; s < sunCount_; ++s)
        collectView(s + 1, false, false, stats.shadows[s]);
    for (uint32_t i = 0; i < localCount_; ++i)
        collectView(1 + sunCount_ + i, false, false, stats.local_shadows);
    vkUnmapMemory(device, readback.memory);
    population.detailed = stats.camera.detailed;
    if (stats.instances) frame.previous_instances = population;
    return valid ? VK_SUCCESS : VK_ERROR_UNKNOWN;
}
}  // namespace gpu
