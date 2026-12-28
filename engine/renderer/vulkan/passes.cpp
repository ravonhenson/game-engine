#include "vulkan/passes.h"

#include "vulkan/check.h"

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
    const auto image    = resources.shadow.handle;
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
        .imageView   = resources.shadow.view,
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
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.shadow);
    // Reuse the depth allocation and unculled caster list. The atlas is cleared
    // once and made readable only after the last tile has finished.
    const auto passes = lighting.shadow_passes();
    const auto tile   = passes > 1 ? size / 2 : size;
    for (uint32_t i = 0; i < passes; ++i) {
        const VkOffset2D origin{int32_t((i % 2) * tile), int32_t((i / 2) * tile)};
        const VkRect2D bounds{origin, {tile, tile}};
        const VkViewport viewport{float(origin.x), float(origin.y), float(tile), float(tile), 0, 1};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &bounds);
        for (const auto& item : draws)
            if (item.cast_shadows) resources.draw(pipelines.layout, item, {.cascade = i});
        instances.draw(true, [&](const engine::Draw& item, gpu::Batch batch) {
            batch.cascade = i;
            if (item.cast_shadows) resources.draw(pipelines.layout, item, batch);
        });
    }
    vkCmdEndRendering(commandBuffer);
    transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, tests,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT);
}

void Passes::toneMap(uint32_t index) {
    transitionImage(commandBuffer, resources.hdr.handle, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    const VkRenderingAttachmentInfo color{.sType     = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                          .imageView = target.views[index],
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
    if (overlay) overlay(commandBuffer);
    vkCmdEndRendering(commandBuffer);
}

void Passes::drawScene(uint32_t imageIndex, std::span<const engine::Draw> draws) {
    if (scene)
        transitionImage(commandBuffer, resources.depth.handle, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
                        0,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);
    const VkRenderingAttachmentInfo depthAttachment{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = resources.depth.view,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp     = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .clearValue  = {.depthStencil = {1, 0}}};
    const VkRenderingAttachmentInfo colorAttachment{
        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView   = scene ? resources.hdr.view : target.views[imageIndex],
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,   // start by clearing to clearValue
        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,  // keep the result so it can be shown
        .clearValue  = {.color = {.float32 = {0.1f, 0.1f, 0.12f, scene ? 0.f : 1.f}}},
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
        auto issue = [&](const engine::Draw& item, gpu::Batch batch) {
            const auto slot = item.material.effect.value_or(lighting.effect).slot;
            auto surface    = pipelines.effects[slot].surface;
            if (!surface) surface = pipelines.effects.front().surface;
            if (surface != bound) {
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface);
                bound = surface;
            }
            resources.draw(pipelines.layout, item, batch);
        };
        for (const auto& item : draws)
            issue(item, {});
        instances.draw(false, issue);
    } else {
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          pipelines.effects.front().surface);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    }
    vkCmdEndRendering(commandBuffer);
}

VkResult Passes::record(uint32_t imageIndex, std::span<const engine::Draw> draws,
                        VkBuffer readback) {
    VK_TRY(vkResetCommandBuffer(commandBuffer, 0));
    const VkCommandBufferBeginInfo beginInfo{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VK_TRY(vkBeginCommandBuffer(commandBuffer, &beginInfo));
    profiler.begin(commandBuffer);

    if (scene) {
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 0,
                                1, &resources.frameSet, 0, nullptr);
        instances.dispatch(commandBuffer);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines.layout, 2,
                                1, &instances.set, 0, nullptr);
        drawShadow(draws);
        transitionImage(commandBuffer, resources.hdr.handle, VK_IMAGE_LAYOUT_UNDEFINED,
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

    profiler.end(commandBuffer);
    VK_TRY(vkEndCommandBuffer(commandBuffer));
    return VK_SUCCESS;
}

}  // namespace gpu
