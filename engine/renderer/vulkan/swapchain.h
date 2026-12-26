#pragma once
#include <vector>

#include "vulkan/context.h"

namespace gpu {

// Acquire, submission and presentation synchronize through these handles.
// An abandoned image and its semaphore and fence are retired as a unit.
struct Swapchain {
    VkSwapchainKHR handle{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    bool canCapture = false;
    bool stale      = false;

    VkResult init(const Context& context, bool scene);
    void clear(VkDevice device);
    VkResult wait(VkDevice device) const;
    VkResult acquire(VkDevice device, uint32_t& imageIndex);
    VkResult submit(const Context& context, uint32_t imageIndex);
    VkResult present(VkQueue queue, uint32_t imageIndex);

private:
    VkSemaphore imageAvailable{};
    std::vector<VkSemaphore> renderFinished;  // one per swapchain image
    VkFence inFlight{};
    VkResult createSyncObjects(VkDevice device);
};

}  // namespace gpu
