#include "vulkan/swapchain.h"

#include <algorithm>
#include <limits>

#include "vulkan/check.h"

namespace gpu {
VkResult Swapchain::init(const Context& context, bool scene, uint32_t frameCount) {
    const auto device         = context.device;
    const auto physicalDevice = context.physicalDevice;
    const auto surface        = context.surface;
    int w, h;
    platform::framebuffer_size(context.window, w, h);
    VkSurfaceCapabilitiesKHR capabilities;
    VK_TRY(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &capabilities));

    // 8-bit BGRA with sRGB encoding: the GPU converts our linear colors on write

    std::vector<VkSurfaceFormatKHR> formats;
    VK_TRY(enumerate(formats, vkGetPhysicalDeviceSurfaceFormatsKHR, physicalDevice, surface));
    if (formats.empty()) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    const auto preferred = std::ranges::find_if(formats, [](const VkSurfaceFormatKHR& f) {
        return f.format == VK_FORMAT_B8G8R8A8_SRGB &&
               f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    });
    const VkSurfaceFormatKHR surfaceFormat =
        preferred != formats.end() ? *preferred : formats.front();

    // The surface usually dictates the size; the max-value sentinel means "you choose"
    extent = capabilities.currentExtent;
    if (extent.width == std::numeric_limits<uint32_t>::max()) {
        extent = {std::clamp(uint32_t(w), capabilities.minImageExtent.width,
                             capabilities.maxImageExtent.width),
                  std::clamp(uint32_t(h), capabilities.minImageExtent.height,
                             capabilities.maxImageExtent.height)};
    }

    // One more than the minimum so we're not stuck waiting on the presentation engine
    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0) {
        imageCount = std::min(imageCount, capabilities.maxImageCount);
    }

    if (scene && preferred == formats.end()) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    canCapture = scene && (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    const VkImageUsageFlags usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (canCapture ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    const VkSwapchainCreateInfoKHR createInfo{
        .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface          = surface,
        .minImageCount    = imageCount,
        .imageFormat      = surfaceFormat.format,
        .imageColorSpace  = surfaceFormat.colorSpace,
        .imageExtent      = extent,
        .imageArrayLayers = 1,
        .imageUsage       = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,  // used by one queue family
        .preTransform     = capabilities.currentTransform,
        .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode      = VK_PRESENT_MODE_FIFO_KHR,  // vsync; the only mode guaranteed to exist
        .clipped          = VK_TRUE,
    };
    VK_TRY(vkCreateSwapchainKHR(device, &createInfo, nullptr, &handle));
    format = surfaceFormat.format;

    VK_TRY(enumerate(images, vkGetSwapchainImagesKHR, device, handle));

    views.resize(images.size());
    for (size_t i = 0; i < images.size(); ++i) {
        const VkImageViewCreateInfo viewInfo{
            .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image            = images[i],
            .viewType         = VK_IMAGE_VIEW_TYPE_2D,
            .format           = format,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        };
        VK_TRY(vkCreateImageView(device, &viewInfo, nullptr, &views[i]));
    }
    return createSyncObjects(device, frameCount);
}
VkResult Swapchain::createSyncObjects(VkDevice device, uint32_t frameCount) {
    const VkSemaphoreCreateInfo semaphoreInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < frameCount; ++i)
        VK_TRY(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &imageAvailable[i]));

    // Presentation may still hold a semaphore after the timeline advances.
    // Each swapchain image has its own render-finished semaphore.
    renderFinished.resize(images.size());
    for (VkSemaphore& semaphore : renderFinished) {
        VK_TRY(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore));
    }

    return VK_SUCCESS;
}
void Swapchain::clear(VkDevice device) {
    for (VkSemaphore semaphore : renderFinished)
        vkDestroySemaphore(device, semaphore, nullptr);
    for (VkSemaphore semaphore : imageAvailable)
        vkDestroySemaphore(device, semaphore, nullptr);
    for (VkImageView view : views)
        vkDestroyImageView(device, view, nullptr);
    vkDestroySwapchainKHR(device, handle,
                          nullptr);  // owns the images; don't destroy them

    images.clear();
    views.clear();
    renderFinished.clear();
    handle         = {};
    imageAvailable = {};
}

VkResult Swapchain::acquire(VkDevice device, uint32_t slot, uint32_t& imageIndex) {
    auto result = vkAcquireNextImageKHR(device, handle, UINT64_MAX, imageAvailable[slot],
                                        VK_NULL_HANDLE, &imageIndex);
    // Any early return after acquire must retire these sync objects before reuse.
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
        stale = true;
    return result;
}
VkResult Swapchain::submit(const Context& context, const FrameCommands& commands, uint32_t slot,
                           uint32_t imageIndex, uint64_t submission, bool uploads) {
    const VkSemaphoreSubmitInfo acquire{
        .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = imageAvailable[slot],
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT};
    const VkSemaphoreSubmitInfo signals[] = {{.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                              .semaphore = renderFinished[imageIndex],
                                              .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
                                             {.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                              .semaphore = context.completed,
                                              .value     = submission,
                                              .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT}};
    const VkCommandBufferSubmitInfo copy{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                         .commandBuffer = commands.upload};
    const VkCommandBufferSubmitInfo draw{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                         .commandBuffer = commands.graphics};
    // Copies never wait for a swapchain image. Their transfer barriers cover subsequent
    // consumers on this queue. A single API call accepts or rejects both batches.
    const VkSubmitInfo2 batches[] = {{.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                      .commandBufferInfoCount = 1,
                                      .pCommandBufferInfos    = &copy},
                                     {.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                      .waitSemaphoreInfoCount   = 1,
                                      .pWaitSemaphoreInfos      = &acquire,
                                      .commandBufferInfoCount   = 1,
                                      .pCommandBufferInfos      = &draw,
                                      .signalSemaphoreInfoCount = 2,
                                      .pSignalSemaphoreInfos    = signals}};
    return context.submit(context.queue, uploads ? 2u : 1u, &batches[uploads ? 0 : 1],
                          VK_NULL_HANDLE);
}
VkResult Swapchain::present(VkQueue queue, uint32_t imageIndex) {
    // Hand the image back to be shown once rendering has finished
    const VkPresentInfoKHR presentInfo{
        .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores    = &renderFinished[imageIndex],
        .swapchainCount     = 1,
        .pSwapchains        = &handle,
        .pImageIndices      = &imageIndex,
    };

    const auto result = vkQueuePresentKHR(queue, &presentInfo);
    stale             = result != VK_SUCCESS;
    return result;
}

}  // namespace gpu
