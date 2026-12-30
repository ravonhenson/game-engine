#include "vulkan/vk_renderer.h"

#include <chrono>
#include <thread>

#include "vulkan/check.h"
#include "vulkan/passes.h"
#include "vulkan/state.h"

namespace {
VkResult beginCommands(VkCommandBuffer cmd) {
    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK_TRY(vkResetCommandBuffer(cmd, 0));
    return vkBeginCommandBuffer(cmd, &begin);
}
}  // namespace

VulkanState::~VulkanState() {
    auto device = context.device;
    if (!device) return;
    vkDeviceWaitIdle(device);
    profiler.clear(device);
    pipelines.clear(device);
    target.clear(device);
    for (auto& slot : frames)
        slot.instances.clear(device);
    culling.clear(device);
    resources.clear();
    // Context is the first member, so the device outlives all its resources.
}

VkResult VulkanState::init(platform::Window* window, bool scene, const assets::Panorama* panorama,
                           bool validation, uint32_t frameCount) {
    if (!frameCount || frameCount > frames.size()) return VK_ERROR_INITIALIZATION_FAILED;
    stats.frames_in_flight = frameCount;
    scene_                 = scene;
    VK_TRY(context.init(window, scene, stats, validation));
    for (uint32_t i = 0; i < frameCount; ++i)
        VK_TRY(context.allocate(frames[i].commands));
    if (scene) {
        resources.physical = context.physicalDevice;
        resources.device   = context.device;
        resources.queue    = context.queue;
        VK_TRY(resources.init(frames.front().commands.upload, frameCount, panorama));
        VK_TRY(culling.init(context.device));
        for (uint32_t i = 0; i < frameCount; ++i) {
            VK_TRY(resources.initFrame(frames[i].data));
            VK_TRY(frames[i].instances.init(resources, culling));
        }
        ++stats.pipelines_created;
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
    }
    const auto frameCount = stats.frames_in_flight;
    VK_TRY(target.init(context, scene_, frameCount));
    if (graph.resize(target.extent, target.format))
        for (auto& slot : frames)
            slot.data.targets = {};
    if (pipelines.format != target.format) {
        pipelines.clear(device);
        VK_TRY(pipelines.init(device, target.format, scene_, resources, culling, stats));
    }
    target.stale = false;
    return VK_SUCCESS;
}

bool VulkanState::releaseAssets() {
    if (context.wait(stats.submitted) != VK_SUCCESS || !assets.release()) return false;
    graph.clear();
    for (auto& slot : frames) {
        slot.data.targets = {};
        slot.data.resetStaging();
    }
    return true;
}

VkResult VulkanState::drainProfiles(std::vector<engine::profile::Frame>& completed) {
    if (terminal_ != VK_SUCCESS) return terminal_;
    if (!profiler.enabled()) return VK_ERROR_INITIALIZATION_FAILED;
    // The next reusable slot is the oldest. Skip unused and already consumed slots.
    for (uint32_t i = 0; i < stats.frames_in_flight; ++i) {
        const auto index = (nextSlot() + i) % stats.frames_in_flight;
        if (!profiler.pending(index)) continue;
        auto& slot = frames[index];
        engine::profile::Frame result;
        VK_TRY(context.wait(slot.commands.submission));
        VK_TRY(profiler.collect(context.device, index, slot.instances, result));
        completed.push_back(result);
    }
    return VK_SUCCESS;
}

VkResult VulkanState::drawFrame(const engine::Camera& camera, std::span<const engine::Draw> draws,
                                engine::PointLight light, const engine::Lighting& lighting,
                                const char* capture, const engine::InstanceScene& population) {
    if (terminal_ != VK_SUCCESS) return terminal_;
    auto result = render(camera, draws, light, lighting, capture, population);
    profiler.finish();
    if (result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_SURFACE_LOST_KHR) terminal_ = result;
    return result;
}

VkResult VulkanState::render(const engine::Camera& camera, std::span<const engine::Draw> draws,
                             engine::PointLight light, const engine::Lighting& lighting,
                             const char* capture, const engine::InstanceScene& population) {
    auto& frame       = stats.frame;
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
    // Slot selection follows successful submissions, independent of swapchain image order.
    const uint32_t slot               = nextSlot();
    auto& [commands, data, instances] = frames[slot];
    {
        engine::profile::Scope timer(timing, frame.fence_ms);
        VK_TRY(context.wait(commands.submission));
    }
    if (data.transientStaging) data.resetStaging();
    resources.freeRetired(commands.submission);
    uint32_t imageIndex = 0;
    VkResult acquired;
    {
        engine::profile::Scope timer(timing, frame.acquire_ms);
        acquired = target.acquire(device, slot, imageIndex);
    }
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) return capture ? acquired : rebuild();
    if (acquired != VK_SUBOPTIMAL_KHR) VK_TRY(acquired);

    if (timing) {
        // Observe the timeline without waiting for the preceding slot. This distinguishes
        // an available second slot from one actually used while older work is pending.
        uint64_t completed{};
        VK_TRY(vkGetSemaphoreCounterValue(device, context.completed, &completed));
        frame.outstanding_at_prepare = static_cast<uint32_t>(stats.submitted - completed);
        engine::profile::Scope timer(true, frame.instances_ms);
        VK_TRY(profiler.collect(device, slot, instances, frame));
    }
    if (scene_) {
        const float aspect = float(target.extent.width) / target.extent.height;
        engine::profile::Scope timer(timing, frame.instances_ms);
        VK_TRY(instances.prepare(resources, population, camera, aspect, lighting.shadow_passes()));
    }
    {
        engine::profile::Scope timer(timing, frame.record_ms);
        const bool history = scene_ && pipelines.effects[lighting.effect.slot].program.history;
        VK_TRY(graph.prepare(resources, data, instances, target, slot, imageIndex, readback,
                             lighting, scene_, history));
        VK_TRY(profiler.preparePasses(device, slot, graph.steps().size()));
        if (scene_) {
            const float aspect = float(target.extent.width) / target.extent.height;
            VK_TRY(resources.updateCamera(data.camera, camera, aspect, light, lighting,
                                          data.targets.previous != nullptr));
        }
    }
    if (resources.uploadsPending) {
        engine::profile::Scope timer(timing, frame.upload_record_ms);
        VK_TRY(beginCommands(commands.upload));
        profiler.begin(commands.upload, slot);
        VK_TRY(resources.recordUploads(commands.upload, data));
        if (resources.uploadsPending) profiler.endUpload(commands.upload);
        VK_TRY(vkEndCommandBuffer(commands.upload));
    }
    {
        engine::profile::Scope timer(timing, frame.record_ms);
        VK_TRY(beginCommands(commands.graphics));
        if (!resources.uploadsPending) profiler.begin(commands.graphics, slot);
        gpu::Passes passes{commands.graphics, target,   pipelines, resources, data,   instances,
                           profiler,          lighting, camera,    scene_,    overlay};
        passes.record(graph, imageIndex, draws, readback.handle);
        profiler.end(commands.graphics);
        VK_TRY(vkEndCommandBuffer(commands.graphics));
        if (timing) instances.setDrawCount(passes.drawCount);
    }
    const uint64_t submission = stats.submitted + 1;
    {
        engine::profile::Scope timer(timing, frame.submit_ms);
        VK_TRY(target.submit(context, commands, slot, imageIndex, submission,
                             resources.uploadsPending));
    }
    // Commit the slot only after the queue accepts both batches. Profiling is optional.
    commands.submission   = submission;
    stats.submitted       = submission;
    const auto priorBytes = resources.uploads.bytes;
    resources.submitted(submission);
    graph.submitted(submission, slot);
    profiler.submitted(submission, resources.uploads.bytes - priorBytes);

    VkResult presented;
    {
        engine::profile::Scope timer(timing, frame.present_ms);
        presented = target.present(context.queue, imageIndex);
    }
    profiler.presented();
    bool saved = true;
    if (capture) {
        VK_TRY(context.wait(submission));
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
