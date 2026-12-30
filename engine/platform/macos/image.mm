#include "platform/image.h"

#include <algorithm>
#include <utility>

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

namespace platform {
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

static bool decode(CGImageSourceRef source, Pixels& pixels, bool data);

bool load_image(const char* path, Pixels& pixels, bool data) {
    @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        return decode(CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr), pixels, data);
    }
}

bool load_image(std::span<const uint8_t> encoded, Pixels& pixels, bool data) {
    @autoreleasepool {
        if (encoded.empty()) return false;
        auto bytes = CFDataCreateWithBytesNoCopy(nullptr, encoded.data(), encoded.size(), kCFAllocatorNull);
        if (!bytes) return false;
        auto source = CGImageSourceCreateWithData(bytes, nullptr);
        CFRelease(bytes);
        return decode(source, pixels, data);
    }
}

static bool decode(CGImageSourceRef source, Pixels& pixels, bool data) {
    @autoreleasepool {
        if (!source) return false;
        auto image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
        CFRelease(source);
        if (!image) return false;
        const auto w = CGImageGetWidth(image), h = CGImageGetHeight(image);
        if (!w || !h || w > 8192 || h > 8192) {
            CGImageRelease(image);
            return false;
        }
        Pixels result{uint32_t(w), uint32_t(h)};
        result.rgba.resize(w * h * 4);
        auto original = CGImageGetColorSpace(image);
        auto space = data && original && CGColorSpaceGetModel(original) == kCGColorSpaceModelRGB
                         ? CGColorSpaceRetain(original)
                         : CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        auto ctx = CGBitmapContextCreate(result.rgba.data(), w, h, 8, 4 * w, space,
                                         kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(space);
        if (ctx) {
            CGContextSetBlendMode(ctx, kCGBlendModeCopy);
            CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
            CGContextRelease(ctx);
        }
        CGImageRelease(image);
        if (!ctx) return false;
        // Core Graphics draws premultiplied RGB. glTF OPAQUE surfaces ignore
        // alpha and BC3 stores straight RGB and alpha in independent blocks.
        for (size_t i = 0; i < result.rgba.size(); i += 4) {
            const unsigned alpha = result.rgba[i + 3];
            if (!alpha || alpha == 255) continue;
            for (size_t c = i; c < i + 3; ++c)
                result.rgba[c] = uint8_t(std::min(255u, (result.rgba[c] * 255u + alpha / 2) / alpha));
        }
        pixels = std::move(result);
        return true;
    }
}

}  // namespace platform
