#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace engine::profile {
using Clock = std::chrono::steady_clock;
inline double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Accumulate into a caller-owned sample. A disabled scope never reads the clock.
class Scope {
public:
    Scope(bool enabled, double& dest) : dest_(enabled ? &dest : nullptr) {
        if (dest_) start_ = Clock::now();
    }
    ~Scope() {
        if (dest_) *dest_ += elapsed_ms(start_);
    }
    Scope(const Scope&)            = delete;
    Scope& operator=(const Scope&) = delete;

private:
    double* dest_;
    Clock::time_point start_;
};

struct Allocations {
    uint64_t count = 0, live = 0, bytes = 0, peak_bytes = 0;
    void acquire(uint64_t size) {
        ++count;
        ++live;
        bytes += size;
        peak_bytes = std::max(bytes, peak_bytes);
    }
    void release(uint64_t size) {
        --live;
        bytes -= size;
    }
};

// Queue families may expose fewer than 64 bits. Durations must fit one counter cycle.
inline std::optional<double> timestamp_ms(uint64_t begin, uint64_t end, unsigned bits,
                                          double period_ns) {
    if (!bits || bits > 64 || period_ns <= 0) return {};
    const auto mask = UINT64_MAX >> (64 - bits);
    return double((end - begin) & mask) * period_ns / 1e6;
}

struct InstanceStats {
    uint32_t supplied = 0, visible = 0, detailed = 0, draws = 0;
    uint64_t buffer_bytes = 0;
};
// Detailed timestamps are opt-in because extra markers can perturb GPU scheduling.
enum class Detail { frame, shadows, cpu, graph };
struct PassTiming {
    std::string name;
    double record_ms = 0;
    std::optional<double> gpu_ms;
};
struct ShadowCascade {
    uint32_t draws = 0, masked_draws = 0;
    uint64_t triangles = 0, masked_triangles = 0;
    std::optional<double> gpu_ms;
};
struct ShadowStats {
    static constexpr uint32_t capacity = 3;
    uint32_t count                     = 0;
    std::array<ShadowCascade, capacity> cascades{};
    std::optional<double> gpu_ms;
};
// Non-empty indirect commands and their payload, independent of how many
// API calls submitted them. Shadow counters are per light-space tile.
struct GeometryCounts {
    uint32_t calls{}, draws{}, objects{}, detailed{};
    uint64_t triangles{};
};
struct GeometryStats {
    uint32_t meshes{}, materials{}, pages{}, ordinary{}, instances{};
    uint64_t buffer_bytes{}, previous_depth{};
    bool reused_groups{};
    GeometryCounts camera, prepass, local_shadows;
    std::array<GeometryCounts, ShadowStats::capacity> shadows{};
};
// Cluster counts are read back only with graph profiling, after slot completion.
struct ClusterStats {
    uint32_t lights{}, unbounded{}, tiles_x{}, tiles_y{}, slices{}, group_capacity{};
    uint32_t active{}, occupied{}, overflow{}, maximum{};
    uint64_t references{}, light_bytes{}, pyramid_bytes{}, list_bytes{}, readback_bytes{};
};
// Present with graph profiling on classified updates. Counts are disjoint.
struct ProbeStateCounts {
    uint32_t valid{}, relocated{}, inactive{};
};
struct Frame {
    // One-based ID for all previous_* values. Zero when there was no result to collect.
    uint64_t completed_submission = 0;
    // CPU times belong to the current render call. fence_ms measures slot reuse.
    // Counted after image acquisition, just before updating the camera and instance streams.
    uint32_t outstanding_at_prepare = 0;
    double upload_record_ms         = 0;
    std::optional<double> poll_to_present_ms;
    double instances_ms = 0;
    std::optional<InstanceStats> previous_instances;
    double fence_ms = 0, acquire_ms = 0, record_ms = 0, submit_ms = 0, present_ms = 0;
    std::optional<double> previous_gpu_ms;
    std::optional<ShadowStats> previous_shadows;
    // In execution order, including each pass's incoming barriers. Graph detail only.
    std::vector<PassTiming> previous_passes;
    std::optional<ClusterStats> previous_clusters;
    std::optional<GeometryStats> previous_geometry;
    std::optional<ProbeStateCounts> previous_probe_states;
    // The upload batch, then the interval to the first pass. Both can include queue waits.
    uint64_t previous_upload_bytes = 0;
    std::optional<double> previous_upload_gpu_ms, previous_before_graph_ms;
};
// Mesh suballocations include alignment padding. Capacity covers live Vulkan pages.
struct MeshMemory {
    uint64_t reservations{}, live{}, bytes{}, pages{}, capacity{};
};
struct ResidentAssets {
    std::size_t meshes = 0, images = 0, texture_sets = 0;
    bool operator==(const ResidentAssets&) const = default;
};
// Imported texture allocations only. Excludes render targets, staging, and
// the built-in environment. Payload includes all levels before device padding.
struct TextureMemory {
    uint64_t bytes = 0, peak_bytes = 0, budget = UINT64_MAX;
    uint64_t payload_bytes = 0, rgba_bytes = 0;
    uint32_t levels = 0, compressed_images = 0;
};
// Cumulative transfers in successfully submitted frames, excluding built-ins.
struct Uploads {
    uint64_t batches = 0, meshes = 0, images = 0, bytes = 0, probe_volumes = 0;
};
// The last accepted dispatch. Count a mesh once per distinct pose, including off-camera geometry.
struct ProbeRayStats {
    uint32_t probes{}, meshes{}, instances{}, built_meshes{};
    uint32_t posed_meshes{},
        skinned_vertices{};  // Active variants and vertices updated this submit.
    bool built_top{}, readback{}, descriptors_updated{};
    uint64_t
        surface_bytes_written{};  // Host writes to the probe direction basis and surface table.
    uint64_t bottom_bytes{}, top_bytes{}, scratch_bytes{}, hit_bytes{};
    bool updated{}, update_readback{};
    bool feedback_enabled{};  // Hit lighting samples history when history_submission is nonzero.
    bool classified{};
    uint64_t placement_bytes{};
    uint32_t levels{}, retained{}, exposed{};  // Grid overlap before placement checks.
    bool adaptive{}, global_change{};
    uint32_t change_regions{};
    uint64_t tracking_bytes{};      // Resident CPU scene data used to detect edits.
    uint64_t history_submission{};  // Zero initializes directly from this observation.
    uint64_t direction_bytes{}, radiance_bytes{}, volume_bytes{};  // Per active buffer.
};
// Last successfully submitted frame. Counts are per light except faces.
struct LocalShadowStats {
    uint32_t requested{}, updated{}, reused{}, deferred{}, faces{};
    uint64_t atlas_bytes{};
};
struct RendererStats {
    LocalShadowStats local_shadows{};
    bool ray_queries = false;
    ProbeRayStats probe_rays{};
    bool indexed_textures      = false;  // Nonuniform sampled image arrays for built-in materials.
    bool gpu_geometry          = false;  // Multi-draw, GPU counts and nonzero firstInstance.
    uint32_t frames_in_flight  = 0;
    uint64_t submitted         = 0;
    uint32_t pipelines_created = 0;
    uint32_t width = 0, height = 0, timestamp_bits = 0;
    double timestamp_period_ns = 0;
    Allocations device_memory;
    ResidentAssets assets;
    MeshMemory meshes;
    TextureMemory textures;
    Uploads uploads;
    Frame frame;
};
}  // namespace engine::profile
