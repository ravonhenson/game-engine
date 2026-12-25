#define VK_USE_PLATFORM_METAL_EXT
#include "platform/platform.h"

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

@interface EngineWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic) bool closeRequested;
@end

@implementation EngineWindowDelegate
- (BOOL)windowShouldClose:(NSWindow*)sender {
    self.closeRequested = true;
    return NO;  // destroy_window closes it
}
@end

struct platform::Window {
    NSWindow* window;
    CAMetalLayer* layer;
    EngineWindowDelegate* delegate;
};

namespace platform {

Window* create_window(int width, int height, const char* title) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];

        // Not resizable until the renderer can recreate its swapchain
        NSWindowStyleMask style =
            NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
        NSWindow* nsWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                                         styleMask:style
                                                           backing:NSBackingStoreBuffered
                                                             defer:NO];
        nsWindow.title = [NSString stringWithUTF8String:title];
        nsWindow.releasedWhenClosed = NO;  // ARC owns it
        [nsWindow center];

        // Layer-hosting view: assign the layer before setting wantsLayer
        CAMetalLayer* layer = [CAMetalLayer layer];
        layer.contentsScale = nsWindow.backingScaleFactor;
        nsWindow.contentView.layer = layer;
        nsWindow.contentView.wantsLayer = YES;

        auto* window = new Window{nsWindow, layer, [EngineWindowDelegate new]};
        nsWindow.delegate = window->delegate;

        [nsWindow makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        return window;
    }
}

void destroy_window(Window* window) {
    @autoreleasepool {
        window->window.delegate = nil;
        [window->window close];
        delete window;
    }
}

// Drain pending events without blocking, so the caller owns the main loop
void poll_events(Window*) {
    @autoreleasepool {
        while (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                   untilDate:[NSDate distantPast]
                                                      inMode:NSDefaultRunLoopMode
                                                     dequeue:YES]) {
            [NSApp sendEvent:event];
        }
    }
}

bool should_close(const Window* window) { return window->delegate.closeRequested; }

void framebuffer_size(const Window* window, int& width, int& height) {
    NSView* view = window->window.contentView;
    NSRect pixels = [view convertRectToBacking:view.bounds];
    width = static_cast<int>(pixels.size.width);
    height = static_cast<int>(pixels.size.height);
}

std::span<const char* const> required_instance_extensions() {
    static constexpr const char* extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_EXT_METAL_SURFACE_EXTENSION_NAME,
    };
    return extensions;
}

VkSurfaceKHR create_surface(Window* window, VkInstance instance) {
    VkMetalSurfaceCreateInfoEXT info{VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT};
    info.pLayer = window->layer;

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (vkCreateMetalSurfaceEXT(instance, &info, nullptr, &surface) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return surface;
}

}  // namespace platform
