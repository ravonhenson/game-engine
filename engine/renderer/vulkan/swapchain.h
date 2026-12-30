#pragma once
#include <array>
#include <vector>

#include "vulkan/context.h"

namespace gpu {

// Acquire, submission and presentation synchronize through these handles.
// Rebuild retires any image and acquire semaphore abandoned by a rejected frame.
struct Swapchain {
    VkSwapchainKHR handle{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    bool canCapture = false;
    bool stale      = false;

    VkResult init(const Context& context, bool scene, uint32_t frameCount);
    void clear(VkDevice device);
    VkResult acquire(VkDevice device, uint32_t slot, uint32_t& imageIndex);
    VkResult submit(const Context& context, const FrameCommands& commands, uint32_t slot,
                    uint32_t imageIndex, uint64_t submission, bool uploads);
    VkResult present(VkQueue queue, uint32_t imageIndex);

private:
    std::array<VkSemaphore, maxFramesInFlight> imageAvailable{};
    std::vector<VkSemaphore> renderFinished;  // one per swapchain image
    VkResult createSyncObjects(VkDevice device, uint32_t frameCount);
};

}  // namespace gpu
