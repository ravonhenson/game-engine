#include <iostream>

#include "controls.h"
#include "vulkan/vk_renderer.h"

int main() {
    auto* window = platform::create_window(800, 600, "Triangle");
    Renderer renderer;
    VkResult result = renderer_init(renderer, window);
    engine::Input input;
    while (result == VK_SUCCESS) {
        platform::poll_events(window, &input);
        if (platform::should_close(window) || input.pressed(sandbox::Bindings{}.quit)) break;
        result = renderer_draw_frame(renderer);
    }

    renderer_shutdown(renderer);
    platform::destroy_window(window);
    if (result != VK_SUCCESS) {
        std::cerr << "Triangle failed with VkResult " << result << '\n';
        return 1;
    }
}
