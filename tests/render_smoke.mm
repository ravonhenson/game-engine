#import <Cocoa/Cocoa.h>

#include "engine/engine.h"
#include "styles.h"
#include "viewer.h"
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

// AppKit can deliver keyboard events without a window number before dispatch.
bool checkMovement(engine::Engine& app) {
    auto fail = [](const char* reason) {
        std::cerr << "Window input check failed: " << reason << '\n';
        return false;
    };
    engine::Input input;
    // Window activation may be delivered on a later poll after the triangle closes.
    for (int attempt = 0; attempt < 100 && !NSApp.keyWindow; ++attempt) {
        if (!app.poll(input)) return false;
        [NSThread sleepForTimeInterval:.01];
    }
    NSWindow* window = NSApp.keyWindow;
    if (!window) {
        std::cerr << "Scene window did not receive keyboard focus\n";
        return false;
    }
    auto post = [](NSEventType type, unsigned short code, NSInteger number, bool repeat = false) {
        auto event = [NSEvent keyEventWithType:type
                                      location:NSZeroPoint
                                 modifierFlags:0
                                     timestamp:0
                                  windowNumber:number
                                       context:nil
                                    characters:@""
                   charactersIgnoringModifiers:@""
                                     isARepeat:repeat
                                       keyCode:code];
        [NSApp postEvent:event atStart:NO];
    };
    const sandbox::Bindings bindings;
    for (NSInteger number : {NSInteger(-1), NSInteger(0), window.windowNumber}) {
        for (unsigned short code : {13, 0, 1, 2, 12, 14}) {
            post(NSEventTypeKeyDown, code, number);
            for (int frame = 0; frame < 2; ++frame) {
                if (!app.poll(input)) return false;
                const auto move = bindings.read(input).motion;
                if (move.forward != (code == 13) - (code == 1) ||
                    move.right != (code == 2) - (code == 0) ||
                    move.up != (code == 14) - (code == 12)) {
                    std::cerr << "Movement failed for key " << code << " window " << number << '\n';
                    return false;
                }
            }
            post(NSEventTypeKeyUp, code, number);
            if (!app.poll(input)) return false;
            const auto move = bindings.read(input).motion;
            if (move.forward || move.right || move.up)
                return fail("movement persisted after release");
        }
    }

    // Resigning and regaining focus between polls must cancel a held key.
    post(NSEventTypeKeyDown, 13, -1);
    if (!app.poll(input) || !input.held(engine::Key::W)) return fail("W was not held");
    NSWindow* other = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 48, 48)
                                                  styleMask:NSWindowStyleMaskTitled
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    [other makeKeyAndOrderFront:nil];
    [window makeKeyAndOrderFront:nil];
    [other close];
    if (!window.keyWindow) return fail("scene window did not regain focus");
    if (!app.poll(input) || input.held(engine::Key::W)) return fail("W survived focus loss");

    sandbox::Viewer viewer(sandbox::courtyard);
    engine::Camera eye{};
    sandbox::Style style{.effect = sandbox::pbr};
    viewer.bindings.forward = {engine::Key::Up, engine::Key::Down};
    post(NSEventTypeKeyDown, 126, -1);  // Up arrow
    post(NSEventTypeKeyDown, 17, -1);   // T
    post(NSEventTypeKeyDown, 31, -1);   // O
    post(NSEventTypeKeyDown, 49, -1);   // Space
    post(NSEventTypeKeyUp, 49, -1);
    if (!viewer.poll(app, eye)) return fail("unexpected exit");
    if (viewer.actions.motion.forward != 1) return fail("remapped arrow");
    if (!viewer.actions.toggle_pause) return fail("Space tap");
    style.toggle(viewer.actions, sandbox::pbr);
    if (style.effect != sandbox::toon || style.outlines) return fail("T/O style toggles");
    post(NSEventTypeKeyDown, 17, -1, true);
    if (!viewer.poll(app, eye) || viewer.actions.toggle_shading || viewer.actions.toggle_outlines ||
        viewer.actions.toggle_pause)
        return fail("repeated toggle");
    for (auto key : {126, 17, 31})
        post(NSEventTypeKeyUp, key, -1);

    // Escape is one binding. The platform must leave the window open.
    post(NSEventTypeKeyDown, 53, -1);
    post(NSEventTypeKeyUp, 53, -1);
    if (viewer.poll(app, eye) || !viewer.actions.quit) return fail("Escape binding");
    return viewer.poll(app, eye) && !viewer.actions.quit;
}

bool playground() {
    engine::Engine app;
    if (!app.open(640, 480, "Scene test", sandbox::programs)) return false;
    if (!checkMovement(app)) return false;
    const auto mesh    = app.load_mesh(ASSET_DIR "block.gltf");
    const auto texture = app.load_texture(ASSET_DIR "tile.png");
    if (!mesh.id || !texture.id || app.load_mesh(ASSET_DIR "missing.gltf").id) return false;

    engine::Draw draws[] = {{mesh, {texture}, {0, 0, -3}}, {mesh, {texture}, {1, 0, -4}}};
    const auto gate      = app.load_model(ASSET_DIR "gatehouse/gate.gltf");
    if (gate.size() != 7 || gate[0].material.normal_scale != .8f ||
        gate[5].material.metallic != .86f || !app.load_model(ASSET_DIR "missing.gltf").empty())
        return false;
    draws[0].material.effect = sandbox::toon;
    sandbox::outline(draws[0].material);
    draws[1].material.effect = sandbox::unlit;
    // A packed frame cannot mix in color surfaces or run on just one object.
    if (app.render({}, draws, {}, {.effect = sandbox::zine})) return false;
    auto packed            = draws[0];
    packed.material.effect = sandbox::zine;
    if (app.render({}, {&packed, 1}) || app.stats().submitted != 0) return false;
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
        if (frame % 2 == 0) {
            sandbox::Style style;
            if (frame % 6 == 2) style.effect = sandbox::zine;
            if (frame % 6 == 4) style.effect = sandbox::pbr;
            const auto lighting = style.apply({.shadows = frame % 4 == 0});
            if (!app.render({{0, 2.6f, 7.2f}}, gate, {}, lighting)) return false;
        } else if (!app.render(eye, draws, {}, sandbox::Style{}.apply({})))
            return false;
    }
    const auto final = app.stats();
    if (!initial.pipelines_created || final.pipelines_created != initial.pipelines_created)
        return false;
    const auto graph = app.inspect_graph();
    if (!graph.pooled_images || graph.history_images) return false;
    if (final.submitted < 20 ||
        final.device_memory.live != initial.device_memory.live + graph.pooled_images ||
        final.device_memory.count < initial.device_memory.count + 2 ||
        (final.timestamp_bits && !final.frame.previous_gpu_ms))
        return false;
    if (app.render(eye, draws, {}, {.sun_direction = {0, 0, 0}})) return false;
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
