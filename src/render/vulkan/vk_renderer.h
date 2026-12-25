#pragma once

#include <memory>

#include "platform/platform.h"

struct VulkanState;
struct Renderer {
    Renderer();
    ~Renderer();
    Renderer(const Renderer&)            = delete;
    Renderer& operator=(const Renderer&) = delete;

    std::unique_ptr<VulkanState> state;
};

[[nodiscard]] VkResult renderer_init(Renderer& renderer, platform::Window* window);
[[nodiscard]] VkResult renderer_draw_frame(Renderer& renderer);
void renderer_shutdown(Renderer& renderer);
