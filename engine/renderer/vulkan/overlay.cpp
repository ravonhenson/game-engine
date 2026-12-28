#include <backends/imgui_impl_vulkan.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "implementation.h"
#include "overlay_renderer.h"

namespace engine {
OverlayRenderer::OverlayRenderer(Engine& app, ImGuiContext* context)
    : app_(app), context_(context) {
    if (!app.impl || app.impl->state->overlay)
        throw std::logic_error("expected an open window without an overlay");
    auto& state  = *app.impl->state;
    auto& device = state.context;
    ImGui_ImplVulkan_InitInfo init{};
    init.ApiVersion          = VK_API_VERSION_1_3;
    init.Instance            = device.vkInstance();
    init.PhysicalDevice      = device.physicalDevice;
    init.Device              = device.device;
    init.QueueFamily         = device.graphicsFamily();
    init.Queue               = device.queue;
    init.DescriptorPoolSize  = 32;
    init.MinImageCount       = 2;
    init.ImageCount          = std::max(2u, static_cast<unsigned>(state.target.images.size()));
    init.UseDynamicRendering = true;
    init.PipelineInfoMain.PipelineRenderingCreateInfo = {
        .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount    = 1,
        .pColorAttachmentFormats = &state.target.format};
    if (!ImGui_ImplVulkan_Init(&init)) throw std::runtime_error("unable to initialize Vulkan UI");
    state.overlay = [this](VkCommandBuffer cmd) {
        if (!pending_) return;
        ImGui::SetCurrentContext(context_);
        ImGui_ImplVulkan_RenderDrawData(std::exchange(pending_, nullptr), cmd);
    };
}

OverlayRenderer::~OverlayRenderer() {
    auto& state   = *app_.impl->state;
    state.overlay = {};
    vkDeviceWaitIdle(state.context.device);
    ImGui::SetCurrentContext(context_);
    ImGui_ImplVulkan_Shutdown();
}

void OverlayRenderer::begin() {
    // A minimized window can skip submission. The next frame invalidates old draw lists.
    pending_ = nullptr;
    auto& io = ImGui::GetIO();
    int width{}, height{};
    platform::framebuffer_size(app_.impl->window, width, height);
    io.DisplayFramebufferScale = {std::max(1.f, width / io.DisplaySize.x),
                                  std::max(1.f, height / io.DisplaySize.y)};
    ImGui_ImplVulkan_NewFrame();
}
}  // namespace engine
