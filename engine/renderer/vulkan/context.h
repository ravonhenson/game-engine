#pragma once
#include "engine/profile.h"
#include "platform/platform.h"

namespace gpu {

constexpr uint32_t maxFramesInFlight = 2;
struct FrameCommands {
    VkCommandBuffer graphics{}, upload{};
    uint64_t submission{};  // Last successful submission using this slot, zero before first use.
};

// Owns the instance, device and graphics queue. The application owns the window.
struct Context {
    Context() = default;
    ~Context();
    Context(const Context&)            = delete;
    Context& operator=(const Context&) = delete;
    VkResult init(platform::Window* owner, bool scene, engine::profile::RendererStats& stats,
                  bool validation, bool probeRays = false);
    platform::Window* window{};
    VkPhysicalDevice physicalDevice{};
    VkDevice device{};
    VkSurfaceKHR surface{};
    VkQueue queue{};
    VkSemaphore completed{};
    VkResult allocate(FrameCommands& commands);
    VkResult wait(uint64_t submission) const;
    PFN_vkQueueSubmit2 submit = vkQueueSubmit2;
    VkInstance vkInstance() const { return instance; }
    uint32_t graphicsFamily() const { return queueFamily; }

private:
    VkInstance instance{};
    VkDebugUtilsMessengerEXT messenger{};
    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger{};
    uint32_t queueFamily{};
    VkCommandPool commandPool{};
    VkResult createInstance(bool validation);
    VkResult pickPhysicalDevice(bool scene, engine::profile::RendererStats& stats, bool rays);
    VkResult createLogicalDevice(engine::profile::RendererStats& stats);
};

}  // namespace gpu
