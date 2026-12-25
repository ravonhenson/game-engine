#define VK_USE_PLATFORM_METAL_EXT
#include "platform/platform.h"

#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>
#include <bitset>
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
    std::bitset<128> keys;
};

namespace platform {

Window* create_window(int width, int height, const char* title) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];

        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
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
        layer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        nsWindow.contentView.layer = layer;
        nsWindow.contentView.wantsLayer = YES;

        auto* window = new Window{nsWindow, layer, [EngineWindowDelegate new], {}};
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
void poll_events(Window* window, engine::Input* input) {
    if (input) *input = {};
    @autoreleasepool {
        while (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                   untilDate:[NSDate distantPast]
                                                      inMode:NSDefaultRunLoopMode
                                                     dequeue:YES]) {
            if (input && event.window == window->window) {
                if (event.type == NSEventTypeLeftMouseDragged) {
                    input->lookX += event.deltaX;
                    input->lookY += event.deltaY;
                }
                if (event.type == NSEventTypeKeyDown || event.type == NSEventTypeKeyUp) {
                    if (!(event.modifierFlags & NSEventModifierFlagCommand)) {
                        if (event.keyCode == 53) window->delegate.closeRequested = YES;
                        if (event.keyCode < 128)
                            window->keys.set(event.keyCode, event.type == NSEventTypeKeyDown);
                        continue;
                    }
                }
            }
            [NSApp sendEvent:event];
        }
        if (!window->window.keyWindow) window->keys.reset();
        if (input) {
            const auto& keys = window->keys;
            input->forward = keys[13] - keys[1];  // W/S
            input->right = keys[2] - keys[0];     // D/A
            input->up = keys[14] - keys[12];      // E/Q
            input->fast = ([NSEvent modifierFlags] & NSEventModifierFlagShift) != 0;
        }
    }
}

bool should_close(const Window* window) { return window->delegate.closeRequested; }

void framebuffer_size(const Window* window, int& width, int& height) {
    if (window->window.miniaturized) {
        width = height = 0;
        return;
    }
    NSView* view = window->window.contentView;
    NSRect pixels = [view convertRectToBacking:view.bounds];
    width = static_cast<int>(pixels.size.width);
    height = static_cast<int>(pixels.size.height);
    if (!CGSizeEqualToSize(window->layer.drawableSize, pixels.size)) {
        window->layer.contentsScale = window->window.backingScaleFactor;
        window->layer.drawableSize = pixels.size;
    }
}

bool load_image(const char* path, Pixels& pixels) {
    @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        auto source = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
        if (!source) return false;
        auto image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
        CFRelease(source);
        if (!image) return false;
        const auto w = CGImageGetWidth(image), h = CGImageGetHeight(image);
        if (!w || !h || w > 8192 || h > 8192) {
            CGImageRelease(image);
            return false;
        }
        pixels.width = w;
        pixels.height = h;
        pixels.rgba.resize(w * h * 4);
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        auto ctx = CGBitmapContextCreate(pixels.rgba.data(), w, h, 8, 4 * w, space,
                                         kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(space);
        if (ctx) {
            CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
            CGContextRelease(ctx);
        }
        CGImageRelease(image);
        return ctx != nullptr;
    }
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
