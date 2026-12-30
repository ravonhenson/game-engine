#pragma once

#include <array>
#include <compare>
#include <map>

#include "engine/render_graph.h"
#include "vulkan/clusters.h"
#include "vulkan/instancing.h"
#include "vulkan/swapchain.h"

namespace gpu {

// Each pool belongs to a timeline-protected slot. Compatible, disjoint logical
// lifetimes share the same VkImage. Across frames we retain the high-water set.
class TargetPool {
public:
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
        cull,
        shadows,
        depth,
        pyramid,
        clusters,
        scene,
        hdrCapture,
        resolve,
        antialias,
        capture,
        clusterCounts,
        present
    };
    // Called with the device idle. Retain history on same-size swapchain recovery.
    bool resize(VkExtent2D extent, VkFormat format);
    void clear();
    void invalidate() { historySubmission_ = 0; }

    VkResult prepare(Resources& resources, FrameResources& frame, const Instancing& instances,
                     const Swapchain& target, uint32_t slot, uint32_t image, const Buffer& capture,
                     const Buffer& linear, const ClusterFrame& clusters,
                     const engine::Lighting& lighting, bool scene, bool history);
    const auto& steps() const { return current_->plan.steps; }
    Operation operation(engine::graph::PassId id) const {
        return current_->ops[engine::graph::index(id)];
    }
    void barriers(VkCommandBuffer cmd, size_t position) const {
        current_->barriers[position].record(cmd, bindings_);
    }
    void submitted(uint64_t submission, uint32_t slot);
    engine::graph::Inspection inspect() const;

private:
    struct Key {
        bool scene, shadows, aa, capture, instances, indirect, compute, poses;
        bool history, previous, recycled;
        bool lights, reuseDepth, clustered, clusterStats, linear;
        auto operator<=>(const Key&) const = default;
    };
    enum class Source {
        window,
        readback,
        hdrReadback,
        prepass,
        lightTable,
        pyramid,
        clusterLists,
        clusterCounts,
        camera,
        environment,
        shadow,
        depth,
        hdr,
        resolved,
        previous,
        population,
        ids,
        poses,
        arguments,
        bounds,
        identities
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
    struct History {
        std::unique_ptr<Image> image;
        bool written{};
    };
    std::array<History, 2> history_;
    uint32_t destination_{};
    uint64_t historySubmission_{};
    engine::EffectId historyEffect_{}, currentEffect_{};

    std::vector<GraphBinding> bindings_;
    uint64_t activeBytes_{};
    Program* current_{};
    const Program* last_{};
    Key key_{};
    engine::graph::Inspection report_;
};

}  // namespace gpu
