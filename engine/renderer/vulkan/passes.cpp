#include "vulkan/passes.h"

#include <algorithm>
#include <vector>

#include "engine/affine.h"
#include "vulkan/shadow_tile.h"

namespace gpu {
namespace {
// Records a layout transition: "finish these earlier writes, then move the image to a new layout
// before these later stages touch it." Images must be in the right layout for each use.
void transitionImage(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                     VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                     VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                     VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
    const VkImageMemoryBarrier2 barrier{
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask        = srcStage,
        .srcAccessMask       = srcAccess,
        .dstStageMask        = dstStage,
        .dstAccessMask       = dstAccess,
        .oldLayout           = from,
        .newLayout           = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image,
        .subresourceRange    = {aspect, 0, 1, 0, 1},
    };
    const VkDependencyInfo dependency{
        .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers    = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}
}  // namespace
void Passes::drawShadow(std::span<const engine::Draw> draws) {
    constexpr auto size = gpu::shadowSize;
    const auto image    = frame.shadow.handle;
    constexpr auto tests =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                    tests,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT);
    const VkRenderingAttachmentInfo depth{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = frame.shadow.view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue  = {.depthStencil = {1, 0}}};
    const VkRect2D area{{0, 0}, {size, size}};
    const VkRenderingInfo info{.sType            = VK_STRUCTURE_TYPE_RENDERING_INFO,
                               .renderArea       = area,
                               .layerCount       = 1,
                               .pDepthAttachment = &depth};
    vkCmdBeginRendering(commandBuffer, &info);
    VkPipeline bound{};
    // Reuse the depth allocation for every cascade. The atlas is cleared
    // once and made readable only after the last tile has finished.
    const auto passes = lighting.shadow_passes();
    const auto tile   = passes > 1 ? size / 2 : size;
    auto* measured    = profiler.beginShadows(commandBuffer, passes);
    for (uint32_t i = 0; i < passes; ++i) {
        const ShadowTile footprint(lighting, camera, i, tile);
        const VkOffset2D origin{int32_t((i % 2) * tile), int32_t((i / 2) * tile)};
        const VkRect2D bounds{origin, {tile, tile}};
        const VkViewport viewport{float(origin.x), float(origin.y), float(tile), float(tile), 0, 1};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &bounds);
        auto issue = [&](const engine::Draw& item, gpu::Batch batch) {
            if (!item.cast_shadows) return;
            // An instance batch shares a mesh, but each placement and pose
            // has a different world bound. Keep its full shadow range.
            if (lighting.cull_shadow_casters && !batch.enabled) {
                const auto& mesh = resources.mesh(item.mesh);
                if (footprint.excludes(item.matrix(), mesh.center, mesh.extent)) return;
            }
            const auto pipeline = item.material.alpha.mode == engine::AlphaMode::mask
                                      ? pipelines.maskedShadow
                                      : pipelines.shadow;
            if (pipeline != bound) {
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                bound = pipeline;
            }
            const auto commands = batch.individual ? batch.count : 1u;
            drawCount += commands;
            if (measured) {
                auto& counters = measured->cascades[i];
                const uint64_t triangles =
                    uint64_t(resources.mesh(item.mesh).count / 3) * batch.count;
                counters.draws += commands;
                counters.triangles += triangles;
                if (item.material.alpha.mode == engine::AlphaMode::mask) {
                    counters.masked_draws += commands;
                    counters.masked_triangles += triangles;
                }
            }
            batch.cascade = i;
            resources.draw(commandBuffer, pipelines.layout, item, batch);
        };
        for (const auto& item : draws)
            issue(item, {});
        instances.draw(true, issue);
        if (measured) profiler.endCascade(commandBuffer, i);
    }
    vkCmdEndRendering(commandBuffer);
    transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, tests,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT);
}

void Passes::toneMap(uint32_t index) {
    transitionImage(
        commandBuffer, frame.depth.handle, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    transitionImage(commandBuffer, frame.hdr.handle, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    if (lighting.antialiasing)
        transitionImage(commandBuffer, frame.resolved.handle, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo color{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = lighting.antialiasing ? frame.resolved.view : target.views[index],
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp      = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo info{.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
                               .renderArea           = {{0, 0}, target.extent},
                               .layerCount           = 1,
                               .colorAttachmentCount = 1,
                               .pColorAttachments    = &color};
    vkCmdBeginRendering(commandBuffer, &info);
    const auto resolve = pipelines.effects[lighting.effect.slot].resolve;
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      resolve ? resolve : pipelines.effects.front().resolve);
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    ++drawCount;
    if (lighting.antialiasing) {
        vkCmdEndRendering(commandBuffer);
        transitionImage(
            commandBuffer, frame.resolved.handle, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        color.imageView = target.views[index];
        vkCmdBeginRendering(commandBuffer, &info);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.antialias);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        ++drawCount;
    }
    if (overlay) overlay(commandBuffer);
    vkCmdEndRendering(commandBuffer);
}

void Passes::drawScene(uint32_t imageIndex, std::span<const engine::Draw> draws) {
    if (scene)
        transitionImage(commandBuffer, frame.depth.handle, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
                        0,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);
    const VkRenderingAttachmentInfo depthAttachment{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = frame.depth.view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue  = {.depthStencil = {1, 0}}};
    const VkRenderingAttachmentInfo colorAttachment{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = scene ? frame.hdr.view : target.views[imageIndex],
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,   // start by clearing to clearValue
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,  // keep the result so it can be shown
        .clearValue  = {.color = {.float32 = {scene ? 0.f : .1f, scene ? 0.f : .1f,
                                             scene ? 0.f : .12f, scene ? 0.f : 1.f}}},
    };
    const VkRenderingInfo renderingInfo{
        .sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea           = {.offset = {0, 0}, .extent = target.extent},
        .layerCount           = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments    = &colorAttachment,
        .pDepthAttachment     = scene ? &depthAttachment : nullptr,
    };

    vkCmdBeginRendering(commandBuffer, &renderingInfo);

    const VkViewport viewport{
        .x        = 0.0f,
        .y        = 0.0f,
        .width    = static_cast<float>(target.extent.width),
        .height   = static_cast<float>(target.extent.height),
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    const VkRect2D scissor{.offset = {0, 0}, .extent = target.extent};
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    if (scene) {
        VkPipeline bound{};
        auto issue = [&](const engine::Draw& item, gpu::Batch batch, bool blend) {
            auto slot = item.material.effect.value_or(lighting.effect).slot;
            if (!pipelines.effects[slot].surface) slot = 0;
            const auto& effect = pipelines.effects[slot];
            const auto surface = blend ? effect.blended : effect.surface;
            if (surface != bound) {
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface);
                bound = surface;
            }
            drawCount += batch.individual ? batch.count : 1u;
            batch.defaultSurface = slot == 0;
            resources.draw(commandBuffer, pipelines.layout, item, batch);
        };
        // Transparent primitives test against opaque depth but do not write it.
        // Sort by projected depth of their transformed bounds, preserving ties.
        struct Pending {
            const engine::Draw* item;
            gpu::Batch batch;
            float depth;
        };
        std::vector<Pending> transparent;
        auto collect = [&](const engine::Draw& item, gpu::Batch batch) {
            if (item.material.alpha.mode != engine::AlphaMode::blend) {
                issue(item, batch, false);
                return;
            }
            const auto center =
                engine::affine::point(item.matrix(), resources.mesh(item.mesh).center);
            transparent.push_back(
                {&item, batch,
                 engine::dot(center, engine::camera_basis(camera.yaw, camera.pitch).forward)});
        };
        for (const auto& item : draws)
            collect(item, {});
        instances.draw(false, collect);
        std::stable_sort(transparent.begin(), transparent.end(),
                         [](const auto& a, const auto& b) { return a.depth > b.depth; });
        for (const auto& next : transparent)
            issue(*next.item, next.batch, true);
    } else {
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          pipelines.effects.front().surface);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        ++drawCount;
    }
    vkCmdEndRendering(commandBuffer);
}

void Passes::record(uint32_t imageIndex, std::span<const engine::Draw> draws, VkBuffer readback) {
    if (scene) {
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 0,
                                1, &frame.frameSet, 0, nullptr);
        instances.dispatch(commandBuffer);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 2,
                                1, &instances.set, 0, nullptr);
        drawShadow(draws);
        transitionImage(commandBuffer, frame.hdr.handle, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
    VkImage image = target.images[imageIndex];

    // UNDEFINED -> COLOR_ATTACHMENT: we don't care about old contents, we're clearing
    transitionImage(
        commandBuffer, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    drawScene(imageIndex, draws);
    if (scene) toneMap(imageIndex);

    if (readback) {
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferImageCopy copy{.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                     .imageExtent = {target.extent.width, target.extent.height, 1}};
        vkCmdCopyImageToBuffer(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback,
                               1, &copy);
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
    } else
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
}

}  // namespace gpu
