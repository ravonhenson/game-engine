#pragma once
#include <algorithm>
#include <cmath>
#include <ostream>
#include <stdexcept>

#include "engine/path_tracer.h"
#ifdef PATH_VULKAN
#include "engine/engine.h"
#include "shadow_capture.h"
#endif

namespace reference {
using engine::trace::Image;
struct Capture {
    Image lit, direct;
    std::vector<float> coverage;
};
#ifdef PATH_VULKAN
// One camera, scene upload and subpixel grid for all terms. Comparison
// images stay scene-linear. The only display captures are the style previews.
class Raster {
    engine::Engine app;
    engine::Camera camera;
    engine::trace::Settings settings;
    assets::SkyMap sky;
    std::vector<engine::Draw> draws;
    uint32_t width, height;
    void checkSize(uint32_t w, uint32_t h) const {
        if (w != width || h != height)
            throw std::runtime_error("Vulkan requested " + std::to_string(width) + "x" +
                                     std::to_string(height) + " but the drawable is " +
                                     std::to_string(w) + "x" + std::to_string(h) +
                                     ". Reduce --size or --grid to fit the desktop.");
    }

public:
    Raster(const engine::trace::Scene& scene, const char* panorama, const engine::Camera& eye,
           const engine::trace::Settings& s, bool validation,
           std::span<const engine::EffectProgram> styles = {}, bool timing = false,
           bool live = false)
        : camera(eye),
          settings(s),
          sky(scene.panorama.pixels.empty() ? nullptr : &scene.panorama),
          width(s.width * s.pixel_grid),
          height(s.height * s.pixel_grid) {
        engine::RendererOptions options;
        options.validation = validation;
        options.probe_rays = live;
        if (!app.open(int(width), int(height), "Reference lighting comparison", styles, nullptr,
                      panorama, options))
            throw std::runtime_error("Cannot open the Vulkan comparison renderer");
        if (live && !app.stats().ray_queries) return;
        if (timing && !app.enable_profiling(engine::profile::Detail::graph))
            throw std::runtime_error("GPU graph timestamps unavailable");
        const auto device = app.stats();
        checkSize(device.width, device.height);
        draws = app.upload_scene(scene);
        if (draws.empty()) throw std::runtime_error(app.asset_error());
    }
    engine::profile::RendererStats stats() const { return app.stats(); }
    engine::Engine& device() { return app; }
    std::vector<engine::Draw>& subjects() { return draws; }
    void setCamera(const engine::Camera& eye) { camera = eye; }
    std::vector<engine::profile::Frame> drain() {
        std::vector<engine::profile::Frame> frames;
        if (!app.drain_profiles(frames)) throw std::runtime_error("GPU timing drain failed");
        return frames;
    }
    void submit(engine::Lighting lighting, engine::Input& input) {
        if (!app.poll(input) || !app.render(camera, draws, {}, lighting))
            throw std::runtime_error("Probe timing interrupted");
        const auto device = app.stats();
        checkSize(device.width, device.height);
    }
    void preview(engine::Lighting lighting, const std::string& file) {
        if (!app.render(camera, draws, {}, lighting, file.c_str()))
            throw std::runtime_error("Vulkan style capture failed: " + file);
    }
    Image sample(engine::Lighting lighting, engine::LightingView view,
                 std::vector<float>* coverage = nullptr) {
        using namespace engine;
        lighting.antialiasing = lighting.temporal_aa = false;
        lighting.lighting_view                       = view;
        const auto& s                                = settings;
        const auto grid                              = s.pixel_grid;
        HdrImage hdr;
        if (!app.render(camera, draws, {}, lighting, nullptr, {}, &hdr))
            throw std::runtime_error("Vulkan HDR capture failed");
        checkSize(hdr.width, hdr.height);
        if (hdr.rgba.size() != size_t(width) * height * 4)
            throw std::runtime_error("Incomplete Vulkan HDR capture");
        const auto pixels = size_t(s.width) * s.height;
        Image output{s.width, s.height, {}};
        output.pixels.resize(pixels);
        if (coverage) coverage->assign(pixels, 1);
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
                if (coverage) (*coverage)[dest] = std::min((*coverage)[dest], p[3]);
                if (view == LightingView::beauty && p[3] < 1 && lighting.environment > 0)
                    value = value + sky.sample(trace::camera_direction(camera, width, height,
                                                                       x + .5f, y + .5f)) *
                                        (lighting.environment * std::clamp(1 - p[3], 0.f, 1.f));
                output.pixels[dest] = output.pixels[dest] + value * (1.f / (grid * grid));
            }
        return output;
    }
    // Time ordinary submissions separately from blocking image readbacks and
    // the one-time upload. Timestamp results belong to earlier submissions.
    void time(engine::Lighting lighting, uint32_t frames, std::ostream& out) {
        // Alternate matched pairs to avoid measuring two different clock
        // regimes. Each of the two frame slots keeps its own stable binding.
        constexpr uint64_t warm = 2 * 24;
        const auto probes       = lighting.probes;
        lighting.antialiasing = lighting.temporal_aa = false;
        const auto start                             = app.stats().submitted;
        uint64_t accepted                            = 0;
        auto collect                                 = [&](const engine::profile::Frame& f) {
            if (f.completed_submission <= start + warm) return;
            if (f.completed_submission != start + warm + accepted + 1 || !f.previous_gpu_ms)
                throw std::runtime_error("Missing GPU frame timing");
            auto scene =
                std::ranges::find(f.previous_passes, "Scene", &engine::profile::PassTiming::name);
            if (scene == f.previous_passes.end() || !scene->gpu_ms)
                throw std::runtime_error("Missing scene timing");
            if (f.previous_upload_bytes)
                throw std::runtime_error("Unexpected upload during probe timing");
            out << ((accepted & 1) ? "on" : "off") << ',' << f.completed_submission << ',' << width
                << ',' << height << ',' << *scene->gpu_ms << ',' << *f.previous_gpu_ms << ','
                << f.previous_upload_bytes << '\n';
            ++accepted;
        };
        engine::Input input;
        for (uint64_t i = 0; i < warm + uint64_t(frames) * 2; ++i) {
            lighting.probes = (i & 1) ? probes : nullptr;
            submit(lighting, input);
            const auto stats = app.stats();
            if (stats.submitted != start + i + 1)
                throw std::runtime_error("Missed probe timing frame");
            collect(stats.frame);
        }
        for (const auto& result : drain())
            collect(result);
        if (accepted != uint64_t(frames) * 2)
            throw std::runtime_error("Incomplete probe timing sequence");
    }
    Capture baseline(engine::Lighting lighting) {
        render_tools::warm_shadows(app, camera, draws, lighting);
        Capture capture;
        capture.lit    = sample(lighting, engine::LightingView::beauty, &capture.coverage);
        capture.direct = sample(lighting, engine::LightingView::direct);
        return capture;
    }
};
#endif
}  // namespace reference
