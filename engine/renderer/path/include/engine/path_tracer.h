#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "assets/model_scene.h"

namespace engine::trace {
using Scene = engine::StaticScene;

struct Settings {
    uint32_t width = 320, height = 180;
    uint32_t seed = 1, bounces = 4;
    // Zero jitters continuously. A power of two through 8 samples a fixed
    // N by N raster grid in each pixel. One uses the pixel center.
    uint32_t pixel_grid                    = 0;
    bool operator==(const Settings&) const = default;
};

enum class Layer {
    beauty,         // Sum of the following three terms in scene-linear RGB.
    direct,         // Visible emission, sun, punctual and direct mesh lighting.
    environment,    // Sky and its first reflection.
    indirect,       // Transport through at least two scattering surfaces.
    unoccluded_sky  // Diagnostic only. First sky reflection without blockers.
};

struct Image {
    uint32_t width{}, height{};
    std::vector<Vec3> pixels;  // Top row first, before exposure and tone mapping.
};
struct Stats {
    uint64_t triangles{}, unique_triangles{}, skipped_degenerate{}, instances{}, nodes{};
    uint64_t textures{}, texture_bytes{}, light_triangles{};
    uint32_t samples{};
    uint64_t rays{}, shadow_rays{};
    std::vector<std::string> notes;
};

class PathTracer {
public:
    // Builds a two-level hierarchy. Replacing the scene discards the film.
    explicit PathTracer(Scene scene, unsigned workers = 0);
    ~PathTracer();
    PathTracer(PathTracer&&) noexcept;
    PathTracer& operator=(PathTracer&&) noexcept;
    void set_scene(Scene scene);
    void reset();
    // A changed camera, emitter, lighting or integrator setting starts a fresh
    // accumulation. Exposure is display-only. Light spans are copied here.
    void render(const Camera& camera, const Lighting& lighting, const Settings& settings,
                uint32_t additional_samples);
    const Stats& stats() const;
    Image image(Layer layer = Layer::beauty) const;
    // Fraction of primary samples hitting a surface. Used to exclude sky in comparisons.
    std::vector<float> coverage() const;
    Vec3 sky(Vec3 unit_direction) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Pixel coordinates include the subpixel offset. Top left corner is (0,0).
Vec3 camera_direction(const Camera& camera, uint32_t width, uint32_t height, float x, float y);
}  // namespace engine::trace
