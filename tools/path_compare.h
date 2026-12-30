#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "engine/path_tracer.h"
#ifdef PATH_VULKAN
#include "engine/engine.h"
#endif

namespace reference {
using engine::trace::Image;
struct Capture {
    Image lit, direct;
    std::vector<float> coverage;
};
#ifdef PATH_VULKAN
// The ordinary Vulkan renderer supplies both scene-linear captures. No
// exposure, tone mapping, anti-aliasing or overlay enters the error metrics.
inline Capture raster(const engine::trace::Scene& scene, const char* panorama,
                      const engine::Camera& camera, engine::Lighting lighting,
                      const engine::trace::Settings& s, bool validation) {
    using namespace engine;
    Engine app;
    RendererOptions options;
    options.validation  = validation;
    const uint32_t grid = s.pixel_grid, width = s.width * grid, height = s.height * grid;
    if (!app.open(int(width), int(height), "Reference lighting comparison", {}, nullptr, panorama,
                  options))
        throw std::runtime_error("Cannot open the Vulkan comparison renderer");
    auto checkSize = [&](uint32_t w, uint32_t h) {
        if (w != width || h != height)
            throw std::runtime_error("Vulkan requested " + std::to_string(width) + "x" +
                                     std::to_string(height) + " but the drawable is " +
                                     std::to_string(w) + "x" + std::to_string(h) +
                                     ". Reduce --size or --grid to fit the desktop.");
    };
    const auto device = app.stats();
    checkSize(device.width, device.height);
    const auto draws = app.upload_scene(scene);
    if (draws.empty()) throw std::runtime_error(app.asset_error());
    lighting.antialiasing = lighting.temporal_aa = false;
    Capture capture;
    const assets::SkyMap sky(scene.panorama.pixels.empty() ? nullptr : &scene.panorama);
    auto sample = [&](Image& output, bool alpha) {
        HdrImage hdr;
        if (!app.render(camera, draws, {}, lighting, nullptr, {}, &hdr))
            throw std::runtime_error("Vulkan HDR capture failed");
        checkSize(hdr.width, hdr.height);
        if (hdr.rgba.size() != size_t(width) * height * 4)
            throw std::runtime_error("Incomplete Vulkan HDR capture");
        const auto pixels = size_t(s.width) * s.height;
        output            = {s.width, s.height, {}};
        output.pixels.resize(pixels);
        if (alpha) capture.coverage.assign(pixels, 1);
        // Resolve premultiplied coverage and average in linear HDR. The tracer
        // visits the identical grid of pixel centers, in a progressive order.
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x) {
                const size_t input = 4 * (size_t(y) * width + x),
                             dest  = size_t(y / grid) * s.width + x / grid;
                const auto* p      = hdr.rgba.data() + input;
                for (unsigned j = 0; j < 4; ++j)
                    if (!std::isfinite(p[j]))
                        throw std::runtime_error("Nonfinite Vulkan reference pixel");
                Vec3 value{p[0], p[1], p[2]};
                if (alpha) {
                    capture.coverage[dest] = std::min(capture.coverage[dest], p[3]);
                    if (p[3] < 1 && lighting.environment > 0)
                        value = value + sky.sample(trace::camera_direction(camera, width, height,
                                                                           x + .5f, y + .5f)) *
                                            (lighting.environment * std::clamp(1 - p[3], 0.f, 1.f));
                }
                output.pixels[dest] = output.pixels[dest] + value * (1.f / (grid * grid));
            }
    };
    sample(capture.lit, true);
    if (lighting.environment == 0)
        capture.direct = capture.lit;
    else {
        lighting.environment = 0;
        sample(capture.direct, false);
    }
    return capture;
}
#endif
}  // namespace reference
