#define VK_USE_PLATFORM_METAL_EXT
#include "platform/platform.h"

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>
#include <array>
#import <QuartzCore/CAMetalLayer.h>

@interface EngineWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic) bool closeRequested;
@property(nonatomic) bool lostFocus;
@end

@implementation EngineWindowDelegate
- (void)windowDidResignKey:(NSNotification*)notification {
    self.lostFocus = true;
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    self.closeRequested = true;
    return NO;  // destroy_window closes it
}
@end

struct platform::Window {
    NSWindow* window;
    CAMetalLayer* layer;
    EngineWindowDelegate* delegate;
    engine::Input devices;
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

static engine::Key physicalKey(unsigned short code) {
    using engine::Key;
    static constexpr auto table = [] {
        std::array<Key, 128> keys{};
        keys[kVK_ANSI_A]     = Key::A;
        keys[kVK_ANSI_B]     = Key::B;
        keys[kVK_ANSI_C]     = Key::C;
        keys[kVK_ANSI_D]     = Key::D;
        keys[kVK_ANSI_E]     = Key::E;
        keys[kVK_ANSI_F]     = Key::F;
        keys[kVK_ANSI_G]     = Key::G;
        keys[kVK_ANSI_H]     = Key::H;
        keys[kVK_ANSI_I]     = Key::I;
        keys[kVK_ANSI_J]     = Key::J;
        keys[kVK_ANSI_K]     = Key::K;
        keys[kVK_ANSI_L]     = Key::L;
        keys[kVK_ANSI_M]     = Key::M;
        keys[kVK_ANSI_N]     = Key::N;
        keys[kVK_ANSI_O]     = Key::O;
        keys[kVK_ANSI_P]     = Key::P;
        keys[kVK_ANSI_Q]     = Key::Q;
        keys[kVK_ANSI_R]     = Key::R;
        keys[kVK_ANSI_S]     = Key::S;
        keys[kVK_ANSI_T]     = Key::T;
        keys[kVK_ANSI_U]     = Key::U;
        keys[kVK_ANSI_V]     = Key::V;
        keys[kVK_ANSI_W]     = Key::W;
        keys[kVK_ANSI_X]     = Key::X;
        keys[kVK_ANSI_Y]     = Key::Y;
        keys[kVK_ANSI_Z]     = Key::Z;
        keys[kVK_UpArrow]    = Key::Up;
        keys[kVK_DownArrow]  = Key::Down;
        keys[kVK_LeftArrow]  = Key::Left;
        keys[kVK_RightArrow] = Key::Right;
        keys[kVK_Space]      = Key::Space;
        keys[kVK_Tab]        = Key::Tab;
        keys[kVK_Escape]     = Key::Escape;
        keys[kVK_Return]     = Key::Enter;
        keys[kVK_Delete]     = Key::Backspace;
        keys[kVK_ForwardDelete] = Key::Delete;
        return keys;
    }();
    return code < table.size() ? table[code] : Key::None;
}

// Drain pending events without blocking, so the caller owns the main loop.
void poll_events(Window* window, engine::Input* input) {
    auto& devices = window->devices;
    devices.begin_frame();
    // A window may lose and regain focus between polls, with no matching key-up.
    auto checkFocus = [&] {
        if (window->delegate.lostFocus) {
            devices.lose_focus();
            window->delegate.lostFocus = false;
        }
    };
    checkFocus();
    @autoreleasepool {
        while (NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                   untilDate:[NSDate distantPast]
                                                      inMode:NSDefaultRunLoopMode
                                                     dequeue:YES]) {
            if (window->window.keyWindow && event.window == window->window) {
                using engine::MouseButton;
                if (event.type == NSEventTypeScrollWheel)
                    devices.scroll(float(event.scrollingDeltaY) *
                                   (event.hasPreciseScrollingDeltas ? .08f : 1.f));
                if (event.type == NSEventTypeLeftMouseDown || event.type == NSEventTypeLeftMouseUp)
                    devices.set(MouseButton::Left, event.type == NSEventTypeLeftMouseDown);
                if (event.type == NSEventTypeRightMouseDown || event.type == NSEventTypeRightMouseUp)
                    devices.set(MouseButton::Right, event.type == NSEventTypeRightMouseDown);
                if (event.type == NSEventTypeLeftMouseDragged)
                    devices.add_drag(MouseButton::Left, event.deltaX, event.deltaY);
                if (event.type == NSEventTypeRightMouseDragged)
                    devices.add_drag(MouseButton::Right, event.deltaX, event.deltaY);
                if (event.type == NSEventTypeOtherMouseDragged && event.buttonNumber == 2)
                    devices.add_drag(MouseButton::Middle, event.deltaX, event.deltaY);
            }
            if (window->window.keyWindow && event.type == NSEventTypeFlagsChanged)
                devices.set(engine::Key::Shift,
                            (event.modifierFlags & NSEventModifierFlagShift) != 0);
            // AppKit may not associate key events with a window until dispatch.
            // Route them by keyboard focus, including window numbers -1 and 0.
            const bool down = event.type == NSEventTypeKeyDown;
            if (window->window.keyWindow && (down || event.type == NSEventTypeKeyUp)) {
                const auto key = physicalKey(event.keyCode);
                // Command shortcuts belong to AppKit. Keep releases to avoid stuck keys.
                if (!down) devices.set(key, false);
                if (!(event.modifierFlags & NSEventModifierFlagCommand)) {
                    if (down && !event.isARepeat) devices.set(key, true);
                    if (down && !(event.modifierFlags & NSEventModifierFlagControl)) {
                        NSString* chars = event.characters;
                        if (chars.length && [chars characterAtIndex:0] >= 32 &&
                            [chars characterAtIndex:0] != 127 &&
                            !([chars characterAtIndex:0] >= 0xf700 && [chars characterAtIndex:0] <= 0xf8ff))
                            devices.enter_text(chars.UTF8String);
                    }
                    continue;
                }
                if (down && !event.isARepeat)
                    devices.shortcut(key, (event.modifierFlags & NSEventModifierFlagShift) != 0);
            }
            [NSApp sendEvent:event];
            checkFocus();
        }
        if (window->window.keyWindow)
            devices.set(engine::Key::Shift,
                        ([NSEvent modifierFlags] & NSEventModifierFlagShift) != 0);
        else
            devices.lose_focus();
        NSView* view = window->window.contentView;
        const NSPoint p = [view convertPoint:window->window.mouseLocationOutsideOfEventStream fromView:nil];
        const auto size = view.bounds.size;
        devices.pointer({float(p.x), float(size.height - p.y), float(size.width), float(size.height),
                         bool(window->window.keyWindow)});
        if (input) *input = devices;
    }
}

bool should_close(const Window* window) { return window->delegate.closeRequested; }
void cancel_close(Window* window) { window->delegate.closeRequested = false; }
void minimum_size(Window* window, int width, int height) {
    window->window.contentMinSize = NSMakeSize(width, height);
}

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

bool save_bgra(const char* path, uint32_t width, uint32_t height, void* pixels) {
    @autoreleasepool {
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        auto context = CGBitmapContextCreate(
            pixels, width, height, 8, width * 4, space,
            static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst) | kCGBitmapByteOrder32Little);
        CGColorSpaceRelease(space);
        if (!context) return false;
        auto image = CGBitmapContextCreateImage(context);
        CGContextRelease(context);
        if (!image) return false;
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        auto dest = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1,
                                                    nullptr);
        bool ok = false;
        if (dest) {
            CGImageDestinationAddImage(dest, image, nullptr);
            ok = CGImageDestinationFinalize(dest);
            CFRelease(dest);
        }
        CGImageRelease(image);
        return ok;
    }
}

bool load_image(const char* path, Pixels& pixels, bool data) {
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
        auto original = CGImageGetColorSpace(image);
        auto space = data && original && CGColorSpaceGetModel(original) == kCGColorSpaceModelRGB
                         ? CGColorSpaceRetain(original)
                         : CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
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
    const VkMetalSurfaceCreateInfoEXT info{.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT,
                                           .pLayer = window->layer};

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (vkCreateMetalSurfaceEXT(instance, &info, nullptr, &surface) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return surface;
}

}  // namespace platform
