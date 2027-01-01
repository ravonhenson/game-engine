#include "vulkan/passes.h"

#include <algorithm>
#include <optional>
#include <vector>

#include "engine/affine.h"
#include "vulkan/ray_queries.h"
#include "vulkan/shadow_tile.h"

namespace gpu {
void Passes::drawShadow(std::span<const engine::Draw> draws, bool punctual) {
    const auto* image   = punctual ? frame.targets.localAtlas : frame.targets.shadow;
    const auto size     = image->extent.width;
    const bool preserve = punctual && local.initialized();
    const VkRenderingAttachmentInfo depth{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = image->view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp      = preserve ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue  = {.depthStencil = {1, 0}}};
    const VkRect2D area{{0, 0}, {size, size}};
    const VkRenderingInfo info{.sType            = VK_STRUCTURE_TYPE_RENDERING_INFO,
                               .renderArea       = area,
                               .layerCount       = 1,
                               .pDepthAttachment = &depth};
    vkCmdBeginRendering(commandBuffer, &info);
    VkPipeline bound{};
    const auto passes = punctual ? local.count() : lighting.shadow_passes();
    const auto tile = punctual ? lighting.local_shadows.tile_size : (passes > 1 ? size / 2 : size);
    auto* measured  = punctual ? nullptr : profiler.beginShadows(commandBuffer, passes);
    for (uint32_t i = 0; i < passes; ++i) {
        std::optional<ShadowTile> footprint;
        if (!punctual) footprint.emplace(lighting, camera, i, tile);
        const auto index    = punctual ? uint32_t(local.face(i).tile) : i;
        const auto columns  = size / tile;
        const auto selector = punctual ? 3u + local.index(i) : i;
        const VkOffset2D origin{int32_t((index % columns) * tile),
                                int32_t((index / columns) * tile)};
        const VkRect2D bounds{origin, {tile, tile}};
        const VkViewport viewport{float(origin.x), float(origin.y), float(tile), float(tile), 0, 1};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &bounds);
        if (preserve) {
            const VkClearAttachment clear{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                                          .clearValue = {.depthStencil = {1, 0}}};
            const VkClearRect rect{bounds, 0, 1};
            vkCmdClearAttachments(commandBuffer, 1, &clear, 1, &rect);
        }
        if (geometry.enabled) {
            drawCount += geometry.draw(commandBuffer, pipelines, GeometryFrame::Pass::shadow,
                                       punctual ? lighting.shadow_passes() + i : i);
            if (measured) profiler.endCascade(commandBuffer, i);
            continue;
        }
        auto issue = [&](const engine::Draw& item, gpu::Batch batch) {
            if (!item.cast_shadows) return;
            // An instance batch shares a mesh, but each placement and pose
            // has a different world bound. Keep its full shadow range.
            if (lighting.cull_shadow_casters &&
                lighting.geometry != engine::GeometryMode::reference && !batch.enabled) {
                const auto& mesh = resources.mesh(item.mesh);
                if (punctual ? local.face(i).excludes(item.matrix(), mesh.center, mesh.extent)
                             : footprint->excludes(item.matrix(), mesh.center, mesh.extent))
                    return;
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
            if (geometry.measured)
                geometry.direct(GeometryFrame::Pass::shadow, resources.mesh(item.mesh).count, batch,
                                selector);
            batch.selector = selector;
            resources.draw(commandBuffer, pipelines.layout, item, batch);
        };
        for (const auto& item : draws)
            issue(item, {});
        instances.draw(true, issue);
        if (measured) profiler.endCascade(commandBuffer, i);
    }
    vkCmdEndRendering(commandBuffer);
}

namespace {
VkRenderingAttachmentInfo attachment(VkImageView view,
                                     VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_DONT_CARE) {
    return {.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = view,
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp      = load,
            .storeOp     = VK_ATTACHMENT_STORE_OP_STORE};
}
}  // namespace

void Passes::viewport(VkExtent2D size, float minDepth) {
    const VkViewport view{0, 0, float(size.width), float(size.height), minDepth, 1};
    const VkRect2D scissor{{0, 0}, size};
    vkCmdSetViewport(commandBuffer, 0, 1, &view);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
}

void Passes::fullscreen(uint32_t index, FrameGraph::Operation op) {
    using Op                = FrameGraph::Operation;
    const auto& t           = frame.targets;
    const bool intermediate = op == Op::resolve && t.resolved;
    const bool filter       = op == Op::temporal;
    const bool finalColor   = !intermediate && !filter;
    const VkExtent2D size   = intermediate ? t.resolved->extent : target.extent;
    VkRenderingAttachmentInfo colors[2]{};
    colors[0] = attachment(finalColor ? target.views[index]
                           : filter   ? t.filtered->view
                                      : t.resolved->view);
    if (filter) colors[1] = attachment(t.metadata->view);
    if (filter || op == Op::temporalPresent)
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 1,
                                1, &frame.confidenceSet, 0, nullptr);
    const VkRenderingInfo info{.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
                               .renderArea           = {{0, 0}, size},
                               .layerCount           = 1,
                               .colorAttachmentCount = filter ? 2u : 1u,
                               .pColorAttachments    = colors};
    vkCmdBeginRendering(commandBuffer, &info);
    viewport(size);
    const auto resolve  = pipelines.effects[lighting.effect.slot].resolve;
    const auto pipeline = filter                      ? pipelines.temporal
                          : op == Op::temporalPresent ? pipelines.temporalPresent
                          : op == Op::antialias       ? pipelines.antialias
                          : resolve                   ? resolve
                                                      : pipelines.effects.front().resolve;
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    ++drawCount;
    if (finalColor && overlay) overlay(commandBuffer);
    vkCmdEndRendering(commandBuffer);
}

void Passes::drawMotion(std::span<const engine::Draw> draws, bool blend) {
    const auto& t                      = frame.targets;
    const auto size                    = t.depth->extent;
    const bool prepass                 = !blend && clusters.reuseDepth;
    VkRenderingAttachmentInfo colors[] = {
        attachment(blend ? t.confidence->view : t.motion->view, VK_ATTACHMENT_LOAD_OP_CLEAR),
        attachment(t.tags->view, VK_ATTACHMENT_LOAD_OP_CLEAR)};
    if (blend) colors[0].clearValue.color.float32[0] = 1;
    const VkRenderingAttachmentInfo depth{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = t.depth->view,
        .imageLayout = prepass ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                               : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        .loadOp      = prepass ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp     = prepass ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_NONE,
        .clearValue  = {.depthStencil = {1, 0}}};
    const VkRenderingInfo info{.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
                               .renderArea           = {{0, 0}, size},
                               .layerCount           = 1,
                               .colorAttachmentCount = blend ? 1u : 2u,
                               .pColorAttachments    = colors,
                               .pDepthAttachment     = &depth};
    if (!geometry.enabled)
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 2,
                                1, &instances.motionSet, 0, nullptr);
    vkCmdBeginRendering(commandBuffer, &info);
    viewport(size);
    if (geometry.enabled) {
        using enum GeometryFrame::Pass;
        drawCount += geometry.draw(commandBuffer, pipelines,
                                   blend     ? transparency
                                   : prepass ? motionDepth
                                             : motion);
    } else {
        const auto pipeline = blend     ? pipelines.motionBlend
                              : prepass ? pipelines.motionDepth
                                        : pipelines.motion;
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        auto emit = [&](const engine::Draw& item, Batch batch) {
            if ((item.material.alpha.mode == engine::AlphaMode::blend) != blend) return;
            // Instance records begin after ordinary draws. The low bit selects the LOD.
            if (geometry.measured && prepass)
                geometry.direct(GeometryFrame::Pass::motionDepth, resources.mesh(item.mesh).count,
                                batch);
            if (batch.enabled) batch.selector = uint32_t(2 * draws.size()) + (batch.selector & 1u);
            drawCount += batch.individual ? batch.count : 1u;
            resources.draw(commandBuffer, pipelines.layout, item, batch);
        };
        if (prepass) {
            for (uint32_t i = 0; i < draws.size(); ++i)
                emit(draws[i], Batch{.selector = i});
            instances.draw(false, emit);
        } else {
            // Reverse the EQUAL replay to keep the first opaque draw on ties.
            // Transparency takes the minimum across layers in either order.
            instances.draw(false, emit, true);
            for (auto i = uint32_t(draws.size()); i > 0; --i)
                emit(draws[i - 1], Batch{.selector = i - 1});
        }
    }
    if (!blend) {
        // EQUAL against the depth clear limits rotational sky velocity to uncovered pixels.
        viewport(size, 1);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.motionSky);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        ++drawCount;
    }
    vkCmdEndRendering(commandBuffer);
    if (prepass && !geometry.enabled)
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 2,
                                1, &instances.set, 0, nullptr);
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
                               .renderArea       = {{0, 0}, frame.targets.prepass->extent},
                               .layerCount       = 1,
                               .pDepthAttachment = &depth};
    vkCmdBeginRendering(commandBuffer, &info);
    viewport(scene ? frame.targets.depth->extent : target.extent);
    if (geometry.enabled) {
        drawCount += geometry.draw(commandBuffer, pipelines, GeometryFrame::Pass::depth);
        vkCmdEndRendering(commandBuffer);
        return;
    }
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
        if (geometry.measured)
            geometry.direct(GeometryFrame::Pass::depth, resources.mesh(item.mesh).count, batch);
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
        .renderArea           = {.offset = {0, 0},
                                 .extent = scene ? frame.targets.depth->extent : target.extent},
        .layerCount           = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments    = &colorAttachment,
        .pDepthAttachment     = scene ? &depthAttachment : nullptr,
    };

    vkCmdBeginRendering(commandBuffer, &renderingInfo);

    viewport(scene ? frame.targets.depth->extent : target.extent);

    if (geometry.enabled)
        drawCount += geometry.draw(commandBuffer, pipelines, GeometryFrame::Pass::scene);
    else if (scene) {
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
            if (geometry.measured)
                geometry.direct(GeometryFrame::Pass::scene, resources.mesh(item.mesh).count, batch);
            batch.emissiveParameters = slot == 0 || effect.program.emissive_parameters;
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
                    std::span<const engine::Draw> draws, VkBuffer readback, VkBuffer linear,
                    VkBuffer diagnostics) {
    auto copy = [&](VkImage image, VkExtent2D size, VkBuffer buffer, VkDeviceSize offset = 0) {
        const VkBufferImageCopy region{.bufferOffset     = offset,
                                       .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                       .imageExtent      = {size.width, size.height, 1}};
        vkCmdCopyImageToBuffer(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer,
                               1, &region);
    };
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
            case Op::skinProbes: rays->recordSkin(commandBuffer, instances.palette()); break;
            case Op::buildAcceleration: rays->recordBuild(commandBuffer); break;
            case Op::placeProbes: rays->placeProbes(commandBuffer); break;
            case Op::readProbeCounts: rays->copyCounts(commandBuffer, frame); break;
            case Op::traceProbes: rays->trace(commandBuffer); break;
            case Op::lightProbes:
                rays->illuminate(commandBuffer, frame.frameSet, instances.palette());
                break;
            case Op::blendProbes: rays->blend(commandBuffer, frame.frameSet); break;
            case Op::readUpdate: rays->copyUpdate(commandBuffer); break;
            case Op::readRays: rays->copy(commandBuffer); break;
            case Op::cull: instances.dispatch(commandBuffer); break;
            case Op::visibility: geometry.cull(commandBuffer, false); break;
            case Op::buildDraws: geometry.pack(commandBuffer, false); break;
            case Op::occlusion: geometry.cull(commandBuffer, true); break;
            case Op::compactDraws: geometry.pack(commandBuffer, true); break;
            case Op::geometryStats: geometry.copyStats(commandBuffer); break;
            case Op::saveDepth: geometry.save(commandBuffer, clusters); break;
            case Op::shadows: drawShadow(draws); break;
            case Op::localShadows: drawShadow(draws, true); break;
            case Op::depth: drawDepth(draws); break;
            case Op::pyramid: clusters.reduce(commandBuffer, clusterPipelines); break;
            case Op::clusters: clusters.assign(commandBuffer, clusterPipelines); break;
            case Op::clusterCounts: clusters.readCounts(commandBuffer); break;
            case Op::scene: drawScene(imageIndex, draws); break;
            case Op::motion: drawMotion(draws, false); break;
            case Op::transparency: drawMotion(draws, true); break;
            case Op::resolve:
            case Op::antialias:
            case Op::temporal:
            case Op::temporalPresent: fullscreen(imageIndex, graph.operation(step.id)); break;
            case Op::hdrCapture:
                copy(frame.targets.hdr->handle, frame.targets.hdr->extent, linear);
                break;
            case Op::temporalCapture: {
                const auto size = frame.targets.motion->extent;
                copy(frame.targets.motion->handle, size, diagnostics);
                copy(frame.targets.filtered->handle, target.extent, diagnostics,
                     VkDeviceSize(size.width) * size.height * 8);
                break;
            }
            case Op::capture: copy(target.images[imageIndex], target.extent, readback); break;
            case Op::present: break;  // The layout transition is the final graph operation.
        }
        if (profiler.timesPasses()) profiler.endPass();
    }
}
}  // namespace gpu
