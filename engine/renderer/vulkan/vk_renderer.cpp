#include "vulkan/vk_renderer.h"

#include <chrono>
#include <thread>

#include "vulkan/check.h"
#include "vulkan/passes.h"
#include "vulkan/state.h"

VulkanState::~VulkanState() {
    auto device = context.device;
    if (!device) return;
    vkDeviceWaitIdle(device);
    profiler.clear(device);
    pipelines.clear(device);
    target.clear(device);
    instances.clear(device);
    resources.clear();
    // Context is the first member, so the device outlives all its resources.
}

VkResult VulkanState::init(platform::Window* window, bool scene) {
    scene_ = scene;
    VK_TRY(context.init(window, scene, profiler.stats));
    if (scene) {
        resources.physical = context.physicalDevice;
        resources.device   = context.device;
        resources.queue    = context.queue;
        resources.cmd      = context.commandBuffer;
        VK_TRY(resources.init());
        VK_TRY(instances.init(resources));
        ++profiler.stats.pipelines_created;
    }
    return rebuild();
}

VkResult VulkanState::rebuild() {
    auto device = context.device;
    // Keep the target stale until every dependency has been recreated. A failed
    // rebuild must never send a retry to a partially initialized swapchain.
    target.stale = true;
    if (target.handle) {
        VK_TRY(vkDeviceWaitIdle(device));
        target.clear(device);
        resources.hdr.reset();
        resources.depth.reset();
    }
    VK_TRY(target.init(context, scene_));
    if (scene_) VK_TRY(resources.createTargets(target.extent));
    if (pipelines.format != target.format) {
        pipelines.clear(device);
        VK_TRY(pipelines.init(device, target.format, scene_, resources, instances, profiler.stats));
    }
    target.stale = false;
    return VK_SUCCESS;
}

VkResult VulkanState::drawFrame(const engine::Camera& camera, std::span<const engine::Draw> draws,
                                engine::PointLight light, const engine::Lighting& lighting,
                                const char* capture, const engine::InstanceScene& population) {
    if (terminal_ != VK_SUCCESS) return terminal_;
    auto result = render(camera, draws, light, lighting, capture, population);
    if (result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_SURFACE_LOST_KHR) terminal_ = result;
    return result;
}

VkResult VulkanState::render(const engine::Camera& camera, std::span<const engine::Draw> draws,
                             engine::PointLight light, const engine::Lighting& lighting,
                             const char* capture, const engine::InstanceScene& population) {
    auto& frame       = profiler.stats.frame;
    frame             = {};
    const bool timing = profiler.enabled();
    const auto device = context.device;
    int width, height;
    platform::framebuffer_size(context.window, width, height);
    if (width <= 0 || height <= 0) {
        if (capture) return VK_ERROR_OUT_OF_DATE_KHR;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        return VK_SUCCESS;
    }
    if (target.stale || width != int(target.extent.width) || height != int(target.extent.height))
        VK_TRY(rebuild());

    gpu::Buffer readback;
    if (capture) {
        if (!target.canCapture) return VK_ERROR_FEATURE_NOT_PRESENT;
        VK_TRY(resources.makeReadback(
            readback, VkDeviceSize(target.extent.width) * target.extent.height * 4));
    }
    {
        engine::profile::Scope timer(timing, frame.fence_ms);
        VK_TRY(target.wait(device));
    }
    uint32_t imageIndex = 0;
    VkResult acquired;
    {
        engine::profile::Scope timer(timing, frame.acquire_ms);
        acquired = target.acquire(device, imageIndex);
    }
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) return capture ? acquired : rebuild();
    if (acquired != VK_SUBOPTIMAL_KHR) VK_TRY(acquired);

    VK_TRY(profiler.collect(device, instances));
    if (scene_) {
        const float aspect = float(target.extent.width) / target.extent.height;
        VK_TRY(resources.updateCamera(camera, aspect, light, lighting));
        engine::profile::Scope timer(timing, frame.instances_ms);
        VK_TRY(instances.prepare(resources, population, camera, aspect, lighting.shadow_passes(),
                                 uint32_t(draws.size())));
    }
    {
        engine::profile::Scope timer(timing, frame.record_ms);
        gpu::Passes passes{context.commandBuffer,
                           target,
                           pipelines,
                           resources,
                           instances,
                           profiler,
                           lighting,
                           scene_,
                           overlay};
        VK_TRY(passes.record(imageIndex, draws, readback.handle));
    }
    {
        engine::profile::Scope timer(timing, frame.submit_ms);
        VK_TRY(target.submit(context, imageIndex));
    }
    profiler.submitted();

    VkResult presented;
    {
        engine::profile::Scope timer(timing, frame.present_ms);
        presented = target.present(context.queue, imageIndex);
    }
    bool saved = true;
    if (capture) {
        VK_TRY(target.wait(device));
        void* pixels = nullptr;
        VK_TRY(vkMapMemory(device, readback.memory, 0, VK_WHOLE_SIZE, 0, &pixels));
        saved = platform::save_bgra(capture, target.extent.width, target.extent.height, pixels);
        vkUnmapMemory(device, readback.memory);
    }
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR ||
        (presented == VK_SUCCESS && acquired == VK_SUBOPTIMAL_KHR)) {
        VK_TRY(rebuild());
    } else {
        VK_TRY(presented);
    }
    return saved ? VK_SUCCESS : VK_ERROR_UNKNOWN;
}

Renderer::Renderer()  = default;
Renderer::~Renderer() = default;

VkResult renderer_init(Renderer& renderer, platform::Window* window) {
    if (!window || renderer.state) return VK_ERROR_INITIALIZATION_FAILED;
    auto state = std::make_unique<VulkanState>();
    VK_TRY(state->init(window, false));
    renderer.state = std::move(state);
    return VK_SUCCESS;
}

VkResult renderer_draw_frame(Renderer& renderer) {
    if (!renderer.state) return VK_ERROR_INITIALIZATION_FAILED;
    return renderer.state->drawFrame();
}

void renderer_shutdown(Renderer& renderer) {
    renderer.state.reset();
}
