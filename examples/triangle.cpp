#include <iostream>

#include "render/vulkan/vk_renderer.h"

int main() {
    auto* window = platform::create_window(800, 600, "Triangle");
    Renderer renderer;
    VkResult result = renderer_init(renderer, window);
    while (result == VK_SUCCESS && !platform::should_close(window)) {
        platform::poll_events(window);
        if (platform::should_close(window)) break;
        result = renderer_draw_frame(renderer);
    }

    renderer_shutdown(renderer);
    platform::destroy_window(window);
    if (result != VK_SUCCESS) {
        std::cerr << "Triangle failed with VkResult " << result << '\n';
        return 1;
    }
}
