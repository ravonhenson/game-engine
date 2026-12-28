#pragma once
#include "engine/profile.h"
#include "platform/platform.h"

namespace gpu {

// Owns the instance, device and graphics queue. The application owns the window.
struct Context {
    Context() = default;
    ~Context();
    Context(const Context&)            = delete;
    Context& operator=(const Context&) = delete;
    VkResult init(platform::Window* owner, bool scene, engine::profile::RendererStats& stats);
    platform::Window* window{};
    VkPhysicalDevice physicalDevice{};
    VkDevice device{};
    VkSurfaceKHR surface{};
    VkQueue queue{};
    VkCommandBuffer commandBuffer{};
    PFN_vkQueueSubmit2 submit = vkQueueSubmit2;
    VkInstance vkInstance() const { return instance; }
    uint32_t graphicsFamily() const { return queueFamily; }

private:
    VkInstance instance{};
    VkDebugUtilsMessengerEXT messenger{};
    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
    uint32_t queueFamily{};
    VkCommandPool commandPool{};
    VkResult createInstance();
    VkResult pickPhysicalDevice(bool scene, engine::profile::RendererStats& stats);
    VkResult createLogicalDevice();
    VkResult createCommandBuffer();
};

}  // namespace gpu
