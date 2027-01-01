#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "engine/engine.h"
#include "platform/platform.h"

namespace {
using namespace engine;
// A fence with subpixel slats. Compare the displayed image to integrated
// coverage, so a featureless blur cannot score well by producing no flicker.
constexpr double pitch = 4.75, thickness = 1.15, slope = .38;
constexpr double white = 2.54 / 3.16;  // Built-in display curve at unit intensity.
constexpr auto path    = "temporal-fence.png";
struct Error {
    double square{}, change{}, signal{}, ideal{};
    size_t count{}, pairs{};
    void add(double actual, double reference, double previous, bool pair) {
        const auto e    = actual - reference;
        const auto mean = white * thickness / pitch;
        square += e * e;
        signal += (actual - mean) * (actual - mean);
        ideal += (reference - mean) * (reference - mean);
        ++count;
        if (pair) {
            change += (e - previous) * (e - previous);
            ++pairs;
        }
    }
    double rms() const { return std::sqrt(square / count); }
    double variation() const { return std::sqrt(change / pairs); }
    double contrast() const { return std::sqrt(signal / ideal); }
};

double coverage(double x) {
    const double d = std::remainder(x, pitch);
    double sum     = 0;
    // Integrate the exact horizontal intersection at 16 vertical midpoints.
    for (unsigned j = 0; j < 16; ++j) {
        const double s = d + slope * ((j + .5) / 16 - .5);
        sum += std::max(0., std::min(s + .5, thickness / 2) - std::max(s - .5, -thickness / 2));
    }
    return white * sum / 16;
}

struct Chart {
    Engine app;
    Input input;
    Camera camera{{0, 0, 4}, 0, 0, .05f, 120, 2};
    std::array<Draw, 2> draws{};
    uint32_t width{}, height{};
    float pixels{};
    Chart() {
        if (!app.open(320, 200, "Subpixel coverage")) throw std::runtime_error("Open failed");
        width  = app.stats().width;
        height = app.stats().height;
        pixels = height * .25f;
        for (int layer = 0; layer < 2; ++layer) {
            std::vector<SurfaceVertex> vertices;
            std::vector<uint32_t> indices;
            auto strip = [&](double x, double half, double tilt) {
                const auto base = uint32_t(vertices.size());
                for (int y : {1, -1})
                    for (int side : {-1, 1})
                        vertices.push_back({{float((x + side * half - y * tilt * height) / pixels),
                                             float(y * 4), 0},
                                            {0, 0, 1}});
                for (auto i : {0u, 1u, 2u, 2u, 1u, 3u})
                    indices.push_back(base + i);
            };
            if (layer == 0) {
                int n = int(width / pitch) + 2;
                for (int i = -n; i <= n; ++i)
                    strip(i * pitch, thickness / 2, slope);
            } else
                strip(0, width, 0);
            auto& d = draws[layer];
            if (!app.set_mesh(d.mesh, vertices, indices))
                throw std::runtime_error("Mesh creation failed");
            d.position.z       = -float(layer);
            d.object_id        = {unsigned(layer) + 1};
            d.material.texture = app.white_texture();
            d.material.unlit   = true;
            if (layer) d.material.tint = {};
        }
    }

    struct Result {
        Error stationary, moving, stopping, held;
    };
    Result run(bool temporal, bool masked = false, double step = .25) {
        draws[0].material.alpha.mode = masked ? AlphaMode::mask : AlphaMode::opaque;
        Lighting light;
        light.shadows     = false;
        light.temporal_aa = temporal;
        app.reset_history();
        platform::Pixels image;
        Result result;
        std::vector<double> previous(size_t(width) * height);
        std::array<double, 256> decode{};
        for (unsigned i = 0; i < decode.size(); ++i) {
            const double x = i / 255.;
            decode[i]      = x < .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
        }
        // Keep the last pan pose for three cycles of jitter, then verify a
        // fourth cycle against the same integrated coverage. Include the
        // first stationary frame in the change measured at the stop.
        for (unsigned frame = 0; frame < 72; ++frame) {
            const double offset = (std::clamp(frame, 23u, 39u) - 23u) * step;
            camera.position.x   = float(offset) / pixels;
            if (!app.poll(input) ||
                !app.render(camera, draws, {}, light, frame >= 16 ? path : nullptr))
                throw std::runtime_error("Fence render failed");
            if (frame < 16) continue;
            if (!platform::load_image(path, image) || image.width != width ||
                image.height != height)
                throw std::runtime_error("Unexpected capture");
            auto& error = frame < 24   ? result.stationary
                          : frame < 40 ? result.moving
                          : frame < 64 ? result.stopping
                                       : result.held;
            for (uint32_t y = 5; y + 5 < height; ++y)
                for (uint32_t x = 8; x + 8 < width; ++x) {
                    const auto k       = size_t(y) * width + x;
                    const double value = decode[image.rgba[4 * k]];
                    const double exact =
                        coverage(x + .5 - .5 * width + offset - slope * (y + .5 - .5 * height));
                    error.add(value, exact, previous[k], frame != 16 && frame != 24);
                    previous[k] = value - exact;
                }
        }
        for (auto* e : {&result.stationary, &result.moving, &result.stopping, &result.held})
            std::cout << (!temporal ? "Spatial"
                          : masked  ? "Temporal masked"
                                    : "Temporal")
                      << " " << step << " px/frame"
                      << (e == &result.stationary ? " static"
                          : e == &result.moving   ? " pan"
                          : e == &result.stopping ? " stop"
                                                  : " held")
                      << "   coverage RMS " << e->rms() << "   error variation " << e->variation()
                      << "   contrast ratio " << e->contrast() << "\n";
        return result;
    }
};
}  // namespace
int main() try {
    Chart chart;
    const auto spatial  = chart.run(false);
    const auto temporal = chart.run(true);
    if (!(temporal.stationary.rms() < .85 * spatial.stationary.rms() &&
          temporal.stationary.variation() < .04 &&
          temporal.moving.rms() < .9 * spatial.moving.rms() &&
          temporal.moving.variation() < .85 * spatial.moving.variation() &&
          temporal.moving.contrast() > .8)) {
        std::cerr << "Temporal filter lost coverage, contrast or stability\n";
        return 1;
    }
    // One cutout used to disable rigid coverage filtering across the entire view.
    const auto masked = chart.run(true, true);
    if (!(masked.stationary.variation() < .01 &&
          masked.moving.variation() < .55 * spatial.moving.variation() &&
          masked.moving.contrast() > .84)) {
        std::cerr << "Alpha-tested geometry destabilized distant edges\n";
        return 1;
    }
    // The foreground now crosses 6.25 pixels per frame while the wall
    // moves by 5. A background motion vector would drag the slat behind.
    const auto fastSpatial = chart.run(false, true, 6.25);
    const auto fastMasked  = chart.run(true, true, 6.25);
    if (!(fastMasked.moving.rms() < .93 * fastSpatial.moving.rms() &&
          fastMasked.moving.variation() < fastSpatial.moving.variation() &&
          fastMasked.moving.contrast() > .82)) {
        std::cerr << "Fast silhouette lost coverage, stability or contrast\n";
        return 1;
    }
    // During convergence keep the RMS change below 2% of the slat's
    // intensity. A frozen pan frame would retain its full moving error.
    for (auto* run : {&masked, &fastMasked}) {
        if (!(run->stopping.variation() < .02 * white && run->held.variation() == 0 &&
              run->held.rms() < run->moving.rms() && run->held.contrast() > .84)) {
            std::cerr << "Distant coverage flickered or lost sharpness after the pan\n";
            return 1;
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
