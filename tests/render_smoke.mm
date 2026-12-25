#import <Cocoa/Cocoa.h>

#include "engine/engine.h"
#include "vulkan/vk_renderer.h"

#include <iostream>

namespace {
bool triangle() {
    auto* window = platform::create_window(480, 320, "Triangle test");
    Renderer renderer;
    auto status = renderer_init(renderer, window);
    for (int frame = 0; frame < 8 && status == VK_SUCCESS; ++frame) {
        platform::poll_events(window);
        status = renderer_draw_frame(renderer);
    }
    renderer_shutdown(renderer);
    platform::destroy_window(window);
    return status == VK_SUCCESS;
}

bool playground() {
    engine::Engine app;
    if (!app.open(640, 480, "Scene test")) return false;
    const auto mesh = app.load_mesh(ASSET_DIR "block.gltf");
    const auto texture = app.load_texture(ASSET_DIR "tile.png");
    if (!mesh.id || !texture.id || app.load_mesh(ASSET_DIR "missing.gltf").id) return false;

    engine::Draw draws[] = {{mesh, {texture}, {0, 0, -3}}, {mesh, {texture}, {1, 0, -4}}};
    if (!app.enable_profiling()) return false;
    const auto initial = app.stats();
    if (!initial.device_memory.live) return false;
    engine::Input input;
    engine::Camera eye{};
    for (int frame = 0; frame < 24; ++frame) {
        if (!app.poll(input)) return false;
        if (frame == 6 || frame == 16) {
            NSWindow* window = NSApp.keyWindow;
            if (!window) return false;
            [window setContentSize:frame == 6 ? NSMakeSize(800, 400) : NSMakeSize(450, 500)];
        }
        eye.yaw += .01f;
        if (!app.render(eye, draws)) return false;
    }
    const auto final = app.stats();
    if (final.submitted < 20 || final.device_memory.live != initial.device_memory.live ||
        final.device_memory.count < initial.device_memory.count + 2 ||
        (final.timestamp_bits && !final.frame.previous_gpu_ms)) return false;
    draws[0].mesh = {};
    return !app.render(eye, draws);
}
}  // namespace

int main() {
    @autoreleasepool {
        if (!triangle() || !playground()) {
            std::cerr << "Renderer smoke test failed\n";
            return 1;
        }
    }
}
