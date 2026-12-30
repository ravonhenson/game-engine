#include "vulkan/passes.h"

#include <algorithm>
#include <vector>

#include "engine/affine.h"
#include "vulkan/shadow_tile.h"

namespace gpu {
void Passes::drawShadow(std::span<const engine::Draw> draws) {
    constexpr auto size = gpu::shadowSize;
    const VkRenderingAttachmentInfo depth{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = frame.targets.shadow->view,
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
            batch.selector = i;
            resources.draw(commandBuffer, pipelines.layout, item, batch);
        };
        for (const auto& item : draws)
            issue(item, {});
        instances.draw(true, issue);
        if (measured) profiler.endCascade(commandBuffer, i);
    }
    vkCmdEndRendering(commandBuffer);
}

void Passes::fullscreen(uint32_t index, bool antialias) {
    const bool finalColor = antialias || !lighting.antialiasing;
    const VkRenderingAttachmentInfo color{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = finalColor ? target.views[index] : frame.targets.resolved->view,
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
    const auto pipeline =
        antialias ? pipelines.antialias : (resolve ? resolve : pipelines.effects.front().resolve);
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    ++drawCount;
    if (finalColor && overlay) overlay(commandBuffer);
    vkCmdEndRendering(commandBuffer);
}

void Passes::sceneViewport() {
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
}

void Passes::drawDepth(std::span<const engine::Draw> draws) {
    const VkRenderingAttachmentInfo depth{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = frame.targets.prepass->view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue  = {.depthStencil = {1, 0}}};
    const VkRenderingInfo info{.sType            = VK_STRUCTURE_TYPE_RENDERING_INFO,
                               .renderArea       = {{0, 0}, target.extent},
                               .layerCount       = 1,
                               .pDepthAttachment = &depth};
    vkCmdBeginRendering(commandBuffer, &info);
    sceneViewport();
    VkPipeline bound{};
    auto issue = [&](const engine::Draw& item, gpu::Batch batch) {
        const auto alpha = item.material.alpha.mode;
        if (alpha == engine::AlphaMode::blend || !pipelines.standardCoverage(item, lighting))
            return;
        const auto pipeline =
            alpha == engine::AlphaMode::mask ? pipelines.maskedDepth : pipelines.depth;
        if (bound != pipeline) {
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound = pipeline;
        }
        drawCount += batch.individual ? batch.count : 1u;
        resources.draw(commandBuffer, pipelines.layout, item, batch);
    };
    for (const auto& item : draws)
        issue(item, {});
    instances.draw(false, issue);
    vkCmdEndRendering(commandBuffer);
}

void Passes::drawScene(uint32_t imageIndex, std::span<const engine::Draw> draws) {
    const VkRenderingAttachmentInfo depthAttachment{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = scene ? frame.targets.depth->view : VK_NULL_HANDLE,
        .imageLayout = clusters.reuseDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                           : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp  = clusters.reuseDepth ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = clusters.reuseDepth ? VK_ATTACHMENT_STORE_OP_NONE : VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.depthStencil = {1, 0}}};
    const VkRenderingAttachmentInfo colorAttachment{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = scene ? frame.targets.hdr->view : target.views[imageIndex],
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

    sceneViewport();

    if (scene) {
        VkPipeline bound{};
        auto issue = [&](const engine::Draw& item, gpu::Batch batch, bool blend) {
            auto slot = item.material.effect.value_or(lighting.effect).slot;
            if (!pipelines.effects[slot].surface) slot = 0;
            const auto& effect = pipelines.effects[slot];
            const auto surface = blend                 ? effect.blended
                                 : clusters.reuseDepth ? pipelines.prepassed
                                                       : effect.surface;
            if (surface != bound) {
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface);
                bound = surface;
            }
            drawCount += batch.individual ? batch.count : 1u;
            batch.defaultSurface = slot == 0;
            if (!batch.enabled) batch.selector = item.material.material_id.value;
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

void Passes::record(const FrameGraph& graph, uint32_t imageIndex,
                    std::span<const engine::Draw> draws, VkBuffer readback, VkBuffer linear) {
    if (scene) {
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 0,
                                1, &frame.frameSet, 0, nullptr);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 2,
                                1, &instances.set, 0, nullptr);
    }
    for (size_t i = 0; i < graph.steps().size(); ++i) {
        const auto& step = graph.steps()[i];
        if (profiler.timesPasses()) profiler.beginPass(commandBuffer, step.name);
        graph.barriers(commandBuffer, i);
        using Op = FrameGraph::Operation;
        switch (graph.operation(step.id)) {
            case Op::cull: instances.dispatch(commandBuffer); break;
            case Op::shadows: drawShadow(draws); break;
            case Op::depth: drawDepth(draws); break;
            case Op::pyramid: clusters.reduce(commandBuffer, clusterPipelines); break;
            case Op::clusters: clusters.assign(commandBuffer, clusterPipelines); break;
            case Op::clusterCounts: clusters.readCounts(commandBuffer); break;
            case Op::scene: drawScene(imageIndex, draws); break;
            case Op::resolve: fullscreen(imageIndex, false); break;
            case Op::antialias: fullscreen(imageIndex, true); break;
            case Op::hdrCapture:
            case Op::capture: {
                const bool hdr = graph.operation(step.id) == Op::hdrCapture;
                const VkBufferImageCopy copy{
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageExtent      = {target.extent.width, target.extent.height, 1}};
                vkCmdCopyImageToBuffer(
                    commandBuffer, hdr ? frame.targets.hdr->handle : target.images[imageIndex],
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hdr ? linear : readback, 1, &copy);
                break;
            }
            case Op::present: break;  // The layout transition is the final graph operation.
        }
        if (profiler.timesPasses()) profiler.endPass();
    }
}
}  // namespace gpu
