#pragma once
#include "engine/engine.h"
#include "vulkan/state.h"

namespace engine {
struct Engine::Impl {
    platform::Window* window = nullptr;
    std::unique_ptr<VulkanState> state;
    ~Impl() {
        state.reset();
        if (window) platform::destroy_window(window);
    }
};
}  // namespace engine
