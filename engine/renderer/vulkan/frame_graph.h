#pragma once

#include <array>
#include <compare>
#include <map>

#include "engine/probe_rays.h"
#include "engine/render_graph.h"
#include "vulkan/clusters.h"
#include "vulkan/geometry.h"
#include "vulkan/swapchain.h"

namespace gpu {
class RayFrame;

// Each pool belongs to a timeline-protected slot. Compatible, disjoint logical
// lifetimes share the same VkImage. Across frames we retain the high-water set.
class TargetPool {
public:
    void trim(const engine::graph::Plan& plan);
    VkResult bind(Resources& resources, VkFormat format, const engine::graph::Plan& plan);
    const Image* operator[](uint32_t physical) const { return bound_[physical]; }
    uint64_t bytes() const { return bytes_; }
    uint32_t count() const { return static_cast<uint32_t>(images_.size()); }

private:
    struct Entry {
        engine::graph::TransientImage spec;
        VkFormat format;
        std::unique_ptr<Image> image;
    };
    std::vector<Entry> images_;
    std::vector<const Image*> bound_;
    uint64_t bytes_{};
};

struct GraphBinding {
    VkImage image{};
    VkBuffer buffer{};
    uint64_t bytes{};
};

// Compile synchronization scopes once per plan. Only handles vary between
// recordings. Vulkan consumes the arrays during vkCmdPipelineBarrier2.
class BarrierBatch {
public:
    BarrierBatch(const engine::graph::Plan& plan, const engine::graph::Step& step);
    void record(VkCommandBuffer cmd, std::span<const GraphBinding> bindings);

private:
    std::vector<VkImageMemoryBarrier2> images_;
    std::vector<VkBufferMemoryBarrier2> buffers_;
    std::vector<uint32_t> imageIds_, bufferIds_;
};

class FrameGraph {
public:
    enum class Operation {
        skinProbes,
        buildAcceleration,
        placeProbes,
        readProbeCounts,
        traceProbes,
        lightProbes,
        blendProbes,
        readUpdate,
        readRays,
        cull,
        visibility,
        buildDraws,
        occlusion,
        compactDraws,
        geometryStats,
        saveDepth,
        shadows,
        localShadows,
        depth,
        pyramid,
        clusters,
        scene,
        hdrCapture,
        resolve,
        motion,
        transparency,
        temporal,
        temporalCapture,
        temporalPresent,
        antialias,
        capture,
        clusterCounts,
        present
    };
    // Called with the device idle. Retain history on same-size swapchain recovery.
    bool resize(VkExtent2D extent, VkFormat format);
    void clear();
    void invalidate() {
        historySubmission_ = temporalSubmission_ = 0;
        previousShading_                         = {};
        currentShading_                          = {};
        prediction_                              = {};
    }
    const DepthHistory& prediction() const { return prediction_; }
    uint64_t temporalPrevious(const engine::Lighting& lighting) const {
        return continuous(lighting) ? temporalSubmission_ : 0;
    }

    VkResult prepare(Resources& resources, FrameResources& frame, const Instancing& instances,
                     const Swapchain& target, uint32_t slot, uint32_t image, const Buffer& capture,
                     const Buffer& linear, const Buffer& diagnostics, const ClusterFrame& clusters,
                     const GeometryFrame& geometry, const TemporalUniforms& temporal,
                     const engine::Lighting& lighting, bool scene, bool history,
                     const RayFrame* rays, const LocalShadows& local);
    const auto& steps() const { return current_->plan.steps; }
    Operation operation(engine::graph::PassId id) const {
        return current_->ops[engine::graph::index(id)];
    }
    void barriers(VkCommandBuffer cmd, size_t position) const {
        current_->barriers[position].record(cmd, bindings_);
    }
    void submitted(uint64_t submission, uint32_t slot, const DepthHistory& snapshot);
    engine::graph::Inspection inspect() const;

private:
    struct Key {
        bool scene, shadows, aa, capture, instances, indirect, compute, poses;
        bool driven, occlusion, predict, priorDepth, geometryStats;
        bool history, previous, recycled;
        bool lights, probes, reuseDepth, clustered, clusterStats, linear;
        bool rayDispatch, raySkin, acceleration, rayReadback, update, classify, probeCounts,
            probeHistory, feedback, updateReadback;
        bool taa, temporalPrevious, temporalRecycled, diagnostics, transparency;
        uint32_t width, height;
        uint32_t localSize;
        bool localUpdate, localCached;
        auto operator<=>(const Key&) const = default;
    };
    enum class Source {
        window,
        readback,
        hdrReadback,
        prepass,
        lightTable,
        probeVolume,
        rayPositions,
        rayTop,
        rayInstances,
        rayObjects,
        rayHits,
        probeLocations,
        probeCountReadback,
        rayCapture,
        rayMaterials,
        rayRadiance,
        previousVolume,
        volumeCapture,
        pyramid,
        clusterLists,
        clusterCounts,
        camera,
        environment,
        shadow,
        localAtlas,
        depth,
        hdr,
        resolved,
        previous,
        population,
        ids,
        poses,
        arguments,
        bounds,
        identities,
        confidence,
        motionData,
        velocity,
        tags,
        filtered,
        metadata,
        previousColor,
        previousMetadata,
        temporalReadback,
        objects,
        visibilityParams,
        masks,
        selected,
        drawBuffer,
        lateMasks,
        lateSelected,
        lateDrawBuffer,
        geometryReadback,
        previousDepth,
        currentDepth
    };
    struct Program {
        engine::graph::Plan plan;
        std::vector<Operation> ops;
        std::vector<Source> sources;
        std::vector<BarrierBatch> barriers;
    };
    Program compile(Key key, const Image& environment) const;
    VkExtent2D extent_{};
    VkFormat format_{};
    std::map<Key, Program> programs_;
    std::array<TargetPool, maxFramesInFlight> pools_;
    std::array<VkExtent2D, maxFramesInFlight> poolExtent_{};
    struct History {
        std::shared_ptr<Image> image;
        bool written{};
    };
    std::array<History, 2> history_;
    // Hold replaced internal-resolution images through each slot's last reader.
    std::array<std::array<std::shared_ptr<Image>, 2>, maxFramesInFlight> retained_;
    uint32_t destination_{};
    struct TemporalTargets {
        std::unique_ptr<Image> color, metadata;
        bool written{};
    };
    std::array<TemporalTargets, 2> temporal_;
    DepthHistory prediction_;
    uint32_t temporalDest_{};
    uint64_t temporalSubmission_{};
    // Both color histories depend on the last successful submission. A new
    // static probe snapshot or a diagnostic layer is a shading discontinuity.
    struct Shading {
        engine::EffectId effect;
        engine::LightingView view;
        std::shared_ptr<const engine::ProbeVolume> probes;
        bool live{}, feedback{}, classify{}, adaptive{};
        engine::LocalShadowFilter local{};
        engine::ProbeRaySettings settings{};
        bool compatible(const Shading& other) const {
            return local == other.local && effect == other.effect && view == other.view &&
                   probes == other.probes && live == other.live && feedback == other.feedback &&
                   classify == other.classify && adaptive == other.adaptive &&
                   (!live || settings.compatible(other.settings));
        }
    };
    static Shading shading(const engine::Lighting& lighting) {
        Shading result{lighting.effect, lighting.lighting_view, lighting.probes};
        result.local = lighting.local_shadows.filter;
        if (const auto* rays = lighting.probe_rays; rays && rays->update) {
            result.live     = true;
            result.feedback = rays->update->feedback;
            result.classify = rays->update->classify;
            result.adaptive = rays->update->adaptive;
            result.settings = rays->settings;
        }
        return result;
    }
    bool continuous(const engine::Lighting& lighting) const {
        const auto* rays = lighting.probe_rays;
        return !(rays && rays->update && rays->update->reset_history) &&
               previousShading_.compatible(shading(lighting));
    }
    Shading previousShading_{}, currentShading_{};
    float jitterX_{}, jitterY_{};
    uint64_t historySubmission_{};

    std::vector<GraphBinding> bindings_;
    uint64_t activeBytes_{};
    Program* current_{};
    const Program* last_{};
    Key key_{};
    engine::graph::Inspection report_;
};

}  // namespace gpu
