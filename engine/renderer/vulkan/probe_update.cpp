#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <type_traits>

#include "vulkan/check.h"
#include "vulkan/ray_queries.h"

namespace gpu {
namespace {
constexpr auto deviceUsage =
    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
static_assert(sizeof(engine::ProbeRadiance) == 32 &&
              offsetof(engine::ProbeRadiance, distance) == 12 &&
              offsetof(engine::ProbeRadiance, emission) == 16 &&
              std::is_trivially_copyable_v<engine::ProbeRadiance>);
static_assert(std::is_trivially_copyable_v<engine::Probe> && sizeof(engine::Probe) == 2912);
}  // namespace

VkResult ProbeScratch::reserve(Resources& r, std::shared_ptr<Buffer>& stream, VkDeviceSize bytes) {
    if (stream && stream->capacity >= bytes) return VK_SUCCESS;
    auto next = std::make_shared<Buffer>();
    VK_TRY(r.makeStorage(*next, bytes, deviceUsage));
    stream = std::move(next);
    return VK_SUCCESS;
}

void RayFrame::releaseUpdate() {
    tracked_.reset();
    previous.reset();
    volume.reset();
    materials.reset();
    lightingTable_.clear();
    radiance.reset();
    updateReadback.reset();
    locations.reset();
}

VkResult RayFrame::prepareUpdate(Resources& r, const engine::ProbeRayRequest& request,
                                 const ProbeHistory& history, std::vector<HitMaterial>&& table) {
    if (!request.update) {
        releaseUpdate();
        return VK_SUCCESS;
    }
    stats.adaptive       = request.update->adaptive;
    stats.radiance_bytes = VkDeviceSize(stats.probes) * engine::ProbeRaySettings::rays_per_probe *
                           sizeof(engine::ProbeRadiance);
    stats.volume_bytes    = VkDeviceSize(stats.probes) * sizeof(engine::Probe);
    stats.update_readback = request.update->readback != nullptr;
    // Empty scenes still dispatch sky rays. Keep a valid graph binding.
    if (table.empty()) table.emplace_back();
    const auto bytes            = table.size() * sizeof(HitMaterial);
    const VkDeviceSize capacity = std::max(stats.probes, request.update->reserve_probes);
    const auto volumeCapacity   = capacity * sizeof(engine::Probe);
    const auto radianceCapacity =
        capacity * engine::ProbeRaySettings::rays_per_probe * sizeof(engine::ProbeRadiance);
    if (volumeCapacity > r.maxStorageBytes || radianceCapacity > r.maxStorageBytes ||
        bytes > r.maxStorageBytes)
        return VK_ERROR_FEATURE_NOT_PRESENT;
    if (table != lightingTable_) {
        if (bytes > materials.capacity) {
            Buffer next;
            VK_TRY(r.makeStream(next, bytes, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT));
            materials.swap(next);
        }
        lightingTable_.clear();
        VK_TRY(materials.write(table.data(), bytes));
        lightingTable_ = std::move(table);
        stats.surface_bytes_written += bytes;
    }
    VK_TRY(ProbeScratch::reserve(r, streams_.radiance, radianceCapacity));
    radiance = streams_.radiance;
    if (!stats.update_readback)
        updateReadback.reset();
    else if (stats.volume_bytes + stats.radiance_bytes > updateReadback.capacity) {
        Buffer next;
        VK_TRY(r.makeReadback(next, stats.volume_bytes + stats.radiance_bytes));
        updateReadback.swap(next);
    }

    if (stats.classified) {
        stats.placement_bytes =
            countBytes + VkDeviceSize(stats.probes) * sizeof(engine::ProbePlacement);
        const auto placementCapacity = countBytes + capacity * sizeof(engine::ProbePlacement);
        if (placementCapacity > locations.capacity) {
            Buffer next;
            VK_TRY(r.makeStorage(next, placementCapacity,
                                 deviceUsage | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
            locations.swap(next);
        }
        parameters_.locations = locations.address();
        parameters_.flags |= 1u;
        // Only explicit ray diagnostics need complete inactive observations.
        if (stats.readback || stats.update_readback) parameters_.flags |= 8u;
    } else
        locations.reset();

    stats.feedback_enabled = request.update->feedback;
    const bool reuse =
        history.current && !request.update->reset_history &&
        history.feedback == stats.feedback_enabled && history.classified == stats.classified &&
        bool(history.tracked) == stats.adaptive && settings_.same_sampling(history.settings);
    overlap        = reuse ? engine::ProbeOverlap::between(settings_.grid, history.settings.grid)
                           : engine::ProbeOverlap{};
    previous       = overlap.retained ? history.current : nullptr;
    stats.retained = overlap.retained;
    stats.exposed  = stats.probes - stats.retained;
    volume         = history.spare;
    if (!volume || volume->buffer.capacity < volumeCapacity) {
        auto next = std::make_shared<ProbeUpload>();
        VK_TRY(r.makeStorage(next->buffer, volumeCapacity, deviceUsage));
        next->pending = false;
        volume        = std::move(next);
    }

    parameters_.analyticSky   = r.analyticSky;
    parameters_.materials     = materials.address();
    parameters_.observations  = radiance->address();
    parameters_.previous      = previous ? previous->buffer.address() : 0;
    parameters_.volume        = volume->buffer.address();
    parameters_.historyWeight = previous ? engine::ProbeUpdate::history_weight : 0.f;
    stats.history_submission  = previous ? history.submission : 0;
    return VK_SUCCESS;
}

// Never rotate on prepare, acquisition, an aborted recording or a failed submit.
// The slot retains both shared pointers until its timeline wait, including when
// a grid change or a frame without an update discards the global history.
void RayFrame::publish(ProbeHistory& history, uint64_t submission) {
    history.spare      = std::move(history.current);
    history.current    = volume;
    history.settings   = settings_;
    history.submission = submission;
    history.feedback   = stats.feedback_enabled;
    history.classified = stats.classified;
    history.tracked.swap(tracked_);
}

VkResult RayFrame::profilePlacements(Resources& r, FrameResources& frame) {
    if (!frame.probeCounts.handle) VK_TRY(r.makeReadback(frame.probeCounts, countBytes));
    parameters_.flags |= 2u;
    return VK_SUCCESS;
}

void RayFrame::placeProbes(VkCommandBuffer cmd) const {
    if (counting()) {
        vkCmdFillBuffer(cmd, locations.handle, 0, countBytes, 0);
        const VkBufferMemoryBarrier2 reset{
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            .srcAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask        = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .dstAccessMask       = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = locations.handle,
            .offset              = 0,
            .size                = countBytes};
        const VkDependencyInfo deps{.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                    .bufferMemoryBarrierCount = 1,
                                    .pBufferMemoryBarriers    = &reset};
        vkCmdPipelineBarrier2(cmd, &deps);
    }
    dispatch(cmd, pipeline_.place, parameters_);
}

void RayFrame::copyCounts(VkCommandBuffer cmd, const FrameResources& frame) const {
    const VkBufferCopy region{0, 0, sizeof(engine::profile::ProbeStateCounts)};
    vkCmdCopyBuffer(cmd, locations.handle, frame.probeCounts.handle, 1, &region);
}

VkResult FrameResources::collectProbeCounts(engine::profile::Frame& frame) const {
    if (!frame.completed_submission || !hasProbeCounts) return VK_SUCCESS;
    engine::profile::ProbeStateCounts counts;
    static_assert(sizeof(counts) == 12);
    void* memory{};
    VK_TRY(vkMapMemory(probeCounts.device, probeCounts.memory, 0, sizeof(counts), 0, &memory));
    std::memcpy(&counts, memory, sizeof(counts));
    vkUnmapMemory(probeCounts.device, probeCounts.memory);
    frame.previous_probe_states = counts;
    return VK_SUCCESS;
}

void RayFrame::copyUpdate(VkCommandBuffer cmd) const {
    const VkBufferCopy samples{0, 0, stats.radiance_bytes};
    const VkBufferCopy grid{0, stats.radiance_bytes, stats.volume_bytes};
    vkCmdCopyBuffer(cmd, radiance->handle, updateReadback.handle, 1, &samples);
    vkCmdCopyBuffer(cmd, volume->buffer.handle, updateReadback.handle, 1, &grid);
}
VkResult RayFrame::readUpdate(engine::ProbeUpdateCapture& output) const {
    engine::ProbeUpdateCapture result;
    result.changes = changes;
    result.rays.resize(stats.radiance_bytes / sizeof(engine::ProbeRadiance));
    std::vector<engine::Probe> data(stats.probes);
    void* mapped{};
    VK_TRY(vkMapMemory(pipeline_.device, updateReadback.memory, 0,
                       stats.radiance_bytes + stats.volume_bytes, 0, &mapped));
    std::memcpy(result.rays.data(), mapped, stats.radiance_bytes);
    std::memcpy(data.data(), static_cast<const std::byte*>(mapped) + stats.radiance_bytes,
                stats.volume_bytes);
    vkUnmapMemory(pipeline_.device, updateReadback.memory);
    try {
        result.volume =
            std::make_shared<const engine::ProbeVolume>(settings_.grid, std::move(data));
    } catch (const std::invalid_argument& error) {
        std::fprintf(stderr, "Invalid probe readback: %s\n", error.what());
        return VK_ERROR_UNKNOWN;
    }
    output = std::move(result);
    return VK_SUCCESS;
}
}  // namespace gpu
