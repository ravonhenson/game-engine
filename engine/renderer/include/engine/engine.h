#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "engine/camera.h"
#include "engine/input.h"
#include "engine/profile.h"
#include "engine/render_graph.h"
#include "engine/scene.h"

namespace engine {
struct SurfaceVertex {
    Vec3 position, normal;
    float u{}, v{};
};

// Metadata from the same active scene as the draw list. Bounds include
// node transforms, and the triangle count includes repeated instances.
struct ModelInfo {
    struct View {
        std::string name;
        Camera camera;
    };
    struct Directional {
        Vec3 direction, radiance;
        LightId light_id{};
    };
    std::vector<View> views;
    std::vector<PointLight> points;
    std::vector<Directional> directionals;
    Vec3 min{}, max{};
    uint64_t triangles{};
    std::vector<SpotLight> spots;
};

// Optional synchronous readback before tone mapping, anti-aliasing or UI.
// Interleaved linear RGBA, top row first. Packed effects return their raw output.
struct HdrImage {
    uint32_t width{}, height{};
    std::vector<float> rgba;
};

// Synchronous diagnostics before presentation sharpening, debug views or UI.
// Motion RG = current minus previous position in output pixels (no jitter).
// BA = predicted previous and current log2 view depth, at render resolution.
// Result RGB = linear display color at output resolution. Alpha holds the
// historical contribution or the negative of a TemporalRejection value.
enum class TemporalRejection { cold = 1, surface, depth, outside, reactive };
struct TemporalImage {
    HdrImage motion, result;
};

struct RendererOptions {
    // Leave API validation on for development. Opt out explicitly for performance runs.
    bool validation = true;
    // Two slots overlap CPU preparation and GPU execution. Use one to serialize reuse.
    uint32_t frames_in_flight = 2;
    // Keep the per-material descriptor path available for compatibility checks.
    bool indexed_textures = true;
};

// Owns the window and its GPU resources. Handles are local to this instance.
class Engine {
public:
    Engine();
    ~Engine();
    // The optional environment is a Radiance HDR panorama. All asset paths,
    // including the panorama, are root-relative when asset_root is supplied.
    [[nodiscard]] bool open(int width, int height, const char* title,
                            std::span<const EffectProgram> effects = {},
                            const char* asset_root = nullptr, const char* environment = nullptr,
                            RendererOptions options = {});
    // Enable before drawing. Use frame.completed_submission to match delayed results.
    [[nodiscard]] bool enable_profiling(profile::Detail detail = profile::Detail::frame);
    [[nodiscard]] profile::RendererStats stats() const;
    // Copy the last submitted graph, including physical storage and dependencies.
    [[nodiscard]] graph::Inspection inspect_graph() const;
    // Call on a camera cut. The next history-enabled resolve starts without history.
    void reset_history();
    // Block for any outstanding profiling results in submission order without presenting.
    // Replaces the output with completed_submission and previous_* fields only.
    [[nodiscard]] bool drain_profiles(std::vector<profile::Frame>& completed);
    // Cap device allocations for imported textures. Reject budgets below current
    // residency and roll back loads exceeding the cap. UINT64_MAX removes it.
    bool set_texture_budget(uint64_t bytes);
    // Returns false on window close. The application chooses its keyboard shortcuts.
    [[nodiscard]] bool poll(Input& input);
    void cancel_close();
    void minimum_size(int width, int height);
    // Each call returns new object and light IDs and shares geometry and material IDs.
    // One draw per active scene node and primitive. Non-identity node transforms
    // are in Draw::world_matrix. Compose a parent with draw.matrix() to place a model.
    [[nodiscard]] std::vector<Draw> load_model(const char* path, ModelInfo* info = nullptr);
    [[nodiscard]] Mesh load_mesh(const char* path);
    // Cleared by the next load. Includes file, stage and failing part when known.
    [[nodiscard]] std::string asset_error() const;
    // Pass an empty handle to create geometry. Only generated meshes can be replaced.
    [[nodiscard]] bool set_mesh(Mesh& handle, std::span<const SurfaceVertex> vertices,
                                std::span<const uint32_t> indices);
    // Frees one generated mesh and clears the handle. No copy of it may be drawn again.
    bool release_mesh(Mesh& handle);
    [[nodiscard]] Texture load_texture(const char* path);
    // Neutral texture for procedural geometry. Released with all other scene assets.
    [[nodiscard]] Texture white_texture();
    // Scene boundary. Wait for queued work, free all loaded assets and invalidate
    // their handles. Release graph attachments and history, keeping the window and built-ins.
    [[nodiscard]] bool release_assets();
    // Replace the default surface between frames. Supply trusted SPIR-V for
    // surface.glsl, or an empty path to restore the built-in shader. Keep
    // successful files available for format changes. Failure keeps the old pass.
    [[nodiscard]] bool reload_surface(const std::string& path);
    [[nodiscard]] bool render(const Camera& camera, std::span<const Draw> objects,
                              PointLight light = {}, Lighting lighting = {},
                              const char* capture_png        = nullptr,
                              const InstanceScene& instances = {}, HdrImage* hdr = nullptr,
                              TemporalImage* temporal = nullptr);

private:
    friend class OverlayRenderer;
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}  // namespace engine
