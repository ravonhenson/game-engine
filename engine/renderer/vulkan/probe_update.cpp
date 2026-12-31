#include <cstddef>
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
static_assert(std::is_trivially_copyable_v<engine::Probe> && sizeof(engine::Probe) == 2880);
}  // namespace

void RayFrame::releaseUpdate() {
    previous.reset();
    volume.reset();
    materials.reset();
    lightingTable_.clear();
    radiance.reset();
    updateReadback.reset();
}

VkResult RayFrame::prepareUpdate(Resources& r, const engine::ProbeRayRequest& request,
                                 const ProbeHistory& history, std::vector<HitMaterial>&& table) {
    if (!request.update) {
        releaseUpdate();
        return VK_SUCCESS;
    }
    settings_            = request.settings;
    stats.radiance_bytes = VkDeviceSize(stats.probes) * engine::ProbeRaySettings::rays_per_probe *
                           sizeof(engine::ProbeRadiance);
    stats.volume_bytes    = VkDeviceSize(stats.probes) * sizeof(engine::Probe);
    stats.update_readback = request.update->readback != nullptr;
    // Empty scenes still dispatch sky rays. Keep a valid graph binding.
    if (table.empty()) table.emplace_back();
    const auto bytes = table.size() * sizeof(HitMaterial);
    if (stats.volume_bytes > r.maxStorageBytes || stats.radiance_bytes > r.maxStorageBytes ||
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
    if (stats.radiance_bytes > radiance.capacity) {
        Buffer next;
        VK_TRY(r.makeStorage(next, stats.radiance_bytes, deviceUsage));
        radiance.swap(next);
    }
    if (!stats.update_readback)
        updateReadback.reset();
    else if (stats.volume_bytes + stats.radiance_bytes > updateReadback.capacity) {
        Buffer next;
        VK_TRY(r.makeReadback(next, stats.volume_bytes + stats.radiance_bytes));
        updateReadback.swap(next);
    }

    stats.feedback_enabled = request.update->feedback;
    const bool reuse       = history.current && !request.update->reset_history &&
                       history.feedback == stats.feedback_enabled &&
                       settings_.compatible(history.settings);
    previous = reuse ? history.current : nullptr;
    volume   = history.spare;
    if (!volume || volume->buffer.capacity != stats.volume_bytes) {
        auto next = std::make_shared<ProbeUpload>();
        VK_TRY(r.makeStorage(next->buffer, stats.volume_bytes, deviceUsage));
        next->pending = false;
        volume        = std::move(next);
    }

    parameters_.analyticSky   = r.analyticSky;
    parameters_.materials     = materials.address();
    parameters_.observations  = radiance.address();
    parameters_.previous      = previous ? previous->buffer.address() : 0;
    parameters_.volume        = volume->buffer.address();
    parameters_.historyWeight = previous ? engine::ProbeUpdate::history_weight : 0.f;
    stats.history_submission  = previous ? history.submission : 0;
    return VK_SUCCESS;
}

// Never rotate on prepare, acquisition, an aborted recording or a failed submit.
// The slot retains both shared pointers until its timeline wait, including when
// a grid change or a frame without an update discards the global history.
void RayFrame::publish(ProbeHistory& history, uint64_t submission) const {
    history.spare      = std::move(history.current);
    history.current    = volume;
    history.settings   = settings_;
    history.submission = submission;
    history.feedback   = stats.feedback_enabled;
}

void RayFrame::copyUpdate(VkCommandBuffer cmd) const {
    const VkBufferCopy samples{0, 0, stats.radiance_bytes};
    const VkBufferCopy grid{0, stats.radiance_bytes, stats.volume_bytes};
    vkCmdCopyBuffer(cmd, radiance.handle, updateReadback.handle, 1, &samples);
    vkCmdCopyBuffer(cmd, volume->buffer.handle, updateReadback.handle, 1, &grid);
}
VkResult RayFrame::readUpdate(engine::ProbeUpdateCapture& output) const {
    engine::ProbeUpdateCapture result;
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
    } catch (const std::invalid_argument&) {
        return VK_ERROR_UNKNOWN;
    }
    output = std::move(result);
    return VK_SUCCESS;
}
}  // namespace gpu
