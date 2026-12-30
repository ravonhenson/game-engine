#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <span>

#include "engine/input.h"
#include "platform/image.h"

// OS layer. One implementation per platform, selected by CMake.
// Nothing outside engine/platform/ should include OS headers.
namespace platform {

struct Window;  // opaque; each platform defines it

Window* create_window(int width, int height, const char* title);
void destroy_window(Window* window);

void poll_events(Window* window, engine::Input* input = nullptr);
bool should_close(const Window* window);
void cancel_close(Window* window);
void minimum_size(Window* window, int width, int height);

// Size in pixels (accounts for Retina scaling)
void framebuffer_size(const Window* window, int& width, int& height);

// Vulkan hooks
std::span<const char* const> required_instance_extensions();
VkSurfaceKHR create_surface(Window* window, VkInstance instance);

}  // namespace platform
