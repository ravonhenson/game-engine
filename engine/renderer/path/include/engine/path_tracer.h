#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/model_scene.h"
#include "engine/probe_rays.h"

namespace engine::trace {
using Scene = engine::StaticScene;

struct Settings {
    uint32_t width = 320, height = 180;
    uint32_t seed = 1, bounces = 4;
    // Zero jitters continuously. A power of two through 8 samples a fixed
    // N by N raster grid in each pixel. One uses the pixel center.
    uint32_t pixel_grid = 0;
    // Optional paired diffuse sky measurement. Start the first sky visibility
    // query this many world units from the receiver, keeping the original rays.
    float sky_visibility_start             = 0;
    bool operator==(const Settings&) const = default;
};

enum class Layer {
    beauty,          // Sum of the following three terms in scene-linear RGB.
    direct,          // Visible emission, sun, punctual and direct mesh lighting.
    environment,     // Sky and its first reflection.
    indirect,        // Transport through at least two scattering surfaces.
    unoccluded_sky,  // Diagnostic only. First sky reflection without blockers.
    // First-surface split, excluding the background. The following five sum to
    // beauty on fully covered pixels. Direct mesh light has its own diffuse term.
    primary,  // Visible emission, sun and punctual light (including direct highlights).
    diffuse_sky,
    diffuse_bounce,
    diffuse_emitters,
    reflected_specular,
    distant_diffuse_sky  // Separate diagnostic only. Zero start reproduces diffuse_sky.
};

struct ProbeSettings {
    static constexpr uint32_t rays_per_probe = ProbeRaySettings::rays_per_probe;
    // As in Settings, count scattering events after the receiver. Zero
    // gives direct sky and emitter irradiance with no reflected contribution.
    uint32_t passes = 1, seed = 1, bounces = 4;
    bool classify{};  // Optional live-style placement before an offline fill.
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
    // Center ray clipped to the camera range. Does not advance the film.
    std::optional<float> focus_distance(const Camera& camera) const;
    // One placement per nominal center. The survey depends on geometry and
    // visibility masks, independently of the camera and radiance rotation.
    std::vector<ProbePlacement> place_probes(const ProbeRaySettings& settings) const;
    // First intersections only. Empty placements trace at nominal centers.
    // For a classified replay, use positions from the same dispatch.
    // Empty directions generate the CPU pattern. Supply captured directions
    // to isolate traversal error from differences in shader math.
    std::vector<ProbeRayHit> trace_probe_rays(
        const ProbeRaySettings& settings, std::span<const Vec3> directions = {},
        std::span<const ProbePlacement> placements = {}) const;
    // Replay live hit lighting, optionally with the previous accepted volume
    // on overlapping cells. Pass the captured changes for live edits.
    std::vector<ProbeRadiance> light_probe_rays(const ProbeRaySettings& settings,
                                                const Lighting& lighting,
                                                std::span<const Vec3> directions = {},
                                                PointLight primary               = {},
                                                const ProbeVolume* previous      = nullptr,
                                                std::span<const ProbePlacement> placements = {},
                                                const ProbeChanges& changes = {}) const;
    // Offline ground truth input for the real-time lookup. Each pass traces
    // 64 directions at every active center without reading or modifying the film.
    std::shared_ptr<const ProbeVolume> fill_probes(const ProbeGrid& grid, const Lighting& lighting,
                                                   const ProbeSettings& settings = {}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Replay one live convolution and temporal update independently of traversal.
// Pass a previous snapshot only for matching history. Null starts a cold volume.
std::shared_ptr<const ProbeVolume> blend_probe_rays(const ProbeRaySettings& settings,
                                                    std::span<const ProbeRadiance> observations,
                                                    std::span<const Vec3> directions = {},
                                                    const ProbeVolume* previous      = nullptr,
                                                    unsigned workers                 = 1,
                                                    std::span<const ProbePlacement> placements = {},
                                                    const ProbeChanges& changes = {});

// Use the same world directions as trace_probe_rays and the offline fill.
std::array<Vec3, ProbeRaySettings::rays_per_probe> probe_directions(
    const ProbeRaySettings& settings, uint32_t probe);

// Pixel coordinates include the subpixel offset. Top left corner is (0,0).
Vec3 camera_direction(const Camera& camera, uint32_t width, uint32_t height, float x, float y);
}  // namespace engine::trace
