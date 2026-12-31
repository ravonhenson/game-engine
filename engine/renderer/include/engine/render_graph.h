#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace engine::graph {

// A handle names one version of a resource. A pass reading an imported version and
// producing a new version uses two handles, as with previous and current history.
enum class ResourceId : uint32_t { invalid = UINT32_MAX };
enum class PassId : uint32_t { invalid = UINT32_MAX };
constexpr uint32_t index(ResourceId id) {
    return static_cast<uint32_t>(id);
}
constexpr uint32_t index(PassId id) {
    return static_cast<uint32_t>(id);
}
constexpr uint32_t unused = UINT32_MAX;

enum class Lifetime { transient, persistent, history, external };
enum class Format { hdr, depth, surface, buffer, metadata, mask };
struct Description {
    Format format;
    uint32_t width = 0, height = 0;  // Buffers are imported, with sizes supplied at binding.
    bool operator==(const Description&) const = default;
};

enum class Access {
    undefined,
    acquired,  // Initial states. Acquired images must wait for the window system.
    colorWrite,
    depthWrite,
    depthRead,  // Read-only attachment tests and shader reads, including compute.
    sample,
    computeSample,
    transferRead,
    present,
    uniformRead,
    computeRead,
    computeWrite,
    vertexRead,
    fragmentRead,
    indirectRead,
    transferWrite,
    accelerationInput,
    accelerationWrite,
    rayQueryRead,
    hostRead
};
struct Use {
    ResourceId resource;
    Access access;
};
struct Barrier {
    ResourceId resource;
    Access before, after;
};
struct Resource {
    std::string name;
    Lifetime lifetime;
    Description description;
    Access initial;
    uint32_t first = unused, last = unused;  // Inclusive positions in the compiled pass list.
    uint32_t physical = unused;              // Index in Plan::transients for a live transient.
};
struct Step {
    PassId id;
    std::string name;
    std::vector<Use> uses;
    std::vector<Barrier> barriers;
};
struct TransientImage {
    Description description;
    bool transfer_source                         = false;
    bool operator==(const TransientImage&) const = default;
};
struct Plan {
    std::string error;
    explicit operator bool() const { return error.empty(); }

    std::vector<Step> steps;
    std::vector<std::string> removed;
    std::vector<Resource> resources;
    std::vector<TransientImage> transients;             // One allocation per entry per frame slot.
    uint64_t transient_bytes = 0, unaliased_bytes = 0;  // Texel estimates, excluding padding.
};

class Graph {
public:
    ResourceId resource(std::string name, Lifetime lifetime, Description description,
                        Access initial = Access::undefined);
    // Only passes with external effects and their dependencies survive compilation.
    // Data dependencies follow the single writer, irrespective of declaration order.
    PassId pass(std::string name, std::vector<Use> uses, bool sideEffect = false,
                std::vector<PassId> after = {});
    [[nodiscard]] Plan compile() const;

private:
    struct Pass {
        std::string name;
        std::vector<Use> uses;
        bool sideEffect;
        std::vector<PassId> after;
    };
    std::vector<Resource> resources_;
    std::vector<Pass> passes_;
};

// A snapshot of the most recently accepted submission. Byte counts are actual
// device allocations. Imported window images have no engine-owned allocation.
struct Inspection {
    uint64_t submission = 0, previous_history = 0, previous_temporal = 0, previous_depth = 0;
    uint32_t render_width = 0, render_height = 0;
    float jitter_x = 0, jitter_y = 0;  // Render pixels, positive right/down.
    uint32_t frame_slot = 0, pooled_images = 0, history_images = 0;
    Plan plan;
    std::vector<uint64_t>
        allocation_bytes;  // Indexed by logical ResourceId. Aliases share storage.
    uint64_t active_transient_bytes = 0, pooled_bytes = 0, history_bytes = 0;
    uint64_t peak_bytes = 0;  // High-water mark of pooled attachments plus history across slots.
};

}  // namespace engine::graph
