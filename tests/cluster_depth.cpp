// Inspect every mip in the actual GPU reduction. A missed edge texel can
// incorrectly cull an entire cluster of lights behind a partially covered tile.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

#include "vulkan/state.h"

#define CHECK(...)                                                                        \
    do {                                                                                  \
        if (!(__VA_ARGS__)) {                                                             \
            std::cerr << "Depth pyramid check at " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                                     \
        }                                                                                 \
    } while (false)

namespace {
using namespace engine;
VKAPI_ATTR VkResult VKAPI_CALL reject(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

int verify(VulkanState& state, const gpu::ClusterFrame& clusters, VkCommandBuffer cmd) {
    auto& r           = state.resources;
    const auto& depth = clusters.hierarchy;
    const auto [w, h] = state.target.extent;
    CHECK(clusters.active() && depth.capacity > 0);
    CHECK(vkQueueWaitIdle(r.queue) == VK_SUCCESS);
    gpu::Buffer copy;
    CHECK(r.makeReadback(copy, depth.capacity) == VK_SUCCESS);
    CHECK(vkResetCommandBuffer(cmd, 0) == VK_SUCCESS);
    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &begin) == VK_SUCCESS);
    VkMemoryBarrier2 barrier{.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                             .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                             .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                             .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                             .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT};
    const VkDependencyInfo info{.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                .memoryBarrierCount = 1,
                                .pMemoryBarriers    = &barrier};
    vkCmdPipelineBarrier2(cmd, &info);
    const VkBufferCopy region{0, 0, depth.capacity};
    vkCmdCopyBuffer(cmd, depth.handle, copy.handle, 1, &region);
    barrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    vkCmdPipelineBarrier2(cmd, &info);
    CHECK(vkEndCommandBuffer(cmd) == VK_SUCCESS);
    const VkCommandBufferSubmitInfo commands{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                             .commandBuffer = cmd};
    const VkSubmitInfo2 submit{.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                               .commandBufferInfoCount = 1,
                               .pCommandBufferInfos    = &commands};
    CHECK(vkQueueSubmit2(r.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS);
    CHECK(vkQueueWaitIdle(r.queue) == VK_SUCCESS);
    void* mapped = nullptr;
    CHECK(vkMapMemory(r.device, copy.memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS);
    auto* values = static_cast<const float*>(mapped);
    // The plane fills the viewport except for the last row and column.
    // An independent closed form supplies the expected maximum at each mip.
    size_t index = 0, errors = 0;
    for (uint32_t scale = 2;; scale *= 2) {
        const auto width = (w + scale - 1) / scale, height = (h + scale - 1) / scale;
        if (scale == clusters.uniforms.grid[3]) CHECK(index == clusters.uniforms.storage[1]);
        CHECK((index + size_t(width) * height) * sizeof(float) <= depth.capacity);
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x) {
                const float expected = x + 1 == width || y + 1 == height ? 1.f : 4.f / 7.f;
                errors += !(std::abs(values[index++] - expected) < 1e-6f);
            }
        if (width == 1 && height == 1) break;
    }
    vkUnmapMemory(r.device, copy.memory);
    std::cout << w << "x" << h << "   depth samples " << index << "   mismatches " << errors
              << "\n";
    CHECK(errors == 0);
    return 0;
}

int draw(VulkanState& state, Mesh& mesh) {
    const auto [w, h] = state.target.extent;
    const float right = 2.f * (float(w) - 2) / h, bottom = -2.f + 4.f / h;
    assets::Geometry quad;
    quad.vertices = {{{-5, bottom, 0}, {0, 0, 1}},
                     {{right, bottom, 0}, {0, 0, 1}},
                     {{right, 4, 0}, {0, 0, 1}},
                     {{-5, 4, 0}, {0, 0, 1}}};
    quad.indices  = {0, 1, 2, 0, 2, 3};
    CHECK(state.assets.setMesh(mesh, quad));
    Draw plane{mesh, {state.assets.whiteTexture()}, {0, 0, -2}};
    const Camera camera{{}, 0, 0, 1, 8, 1};
    std::vector<PointLight> points(257, {{0, 0, -1}, {.01f, .01f, .01f}, 1.5f});
    Lighting lighting{.shadows = false, .points = points, .light_mode = LightMode::clustered};
    auto submit = [&] { return state.drawFrame(camera, {&plane, 1}, {}, lighting); };
    // A rejected submission must leave the cache, slot and counters retryable.
    const auto before     = state.stats.submitted;
    const auto realSubmit = state.context.submit;
    state.context.submit  = reject;
    CHECK(submit() == VK_ERROR_OUT_OF_HOST_MEMORY && state.stats.submitted == before);
    state.context.submit = realSubmit;
    CHECK(submit() == VK_SUCCESS && submit() == VK_SUCCESS);
    auto& a = state.frames[0];
    auto& b = state.frames[1];
    CHECK(a.clusters.lists.handle != b.clusters.lists.handle &&
          a.clusters.hierarchy.handle != b.clusters.hierarchy.handle &&
          a.clusters.lights.handle != b.clusters.lights.handle);
    std::vector<profile::Frame> tail;
    CHECK(state.drainProfiles(tail) == VK_SUCCESS && tail.size() == 2);
    for (size_t i = 0; i < tail.size(); ++i) {
        const auto& f = tail[i];
        CHECK(f.completed_submission == before + i + 1);
        CHECK(f.previous_clusters && f.previous_clusters->lights == points.size() &&
              !f.previous_clusters->overflow && f.previous_clusters->maximum == points.size());
        CHECK(!verify(state, state.frames[i].clusters, state.frames[i].commands.graphics));
    }
    return 0;
}
}  // namespace

int main() {
    std::unique_ptr<platform::Window, decltype(&platform::destroy_window)> window(
        platform::create_window(353, 211, "Depth pyramid edges"), platform::destroy_window);
    CHECK(window);
    VulkanState state;
    CHECK(state.init(window.get(), true) == VK_SUCCESS);
    CHECK(state.profiler.enable(state.context.device, engine::profile::Detail::graph) ==
          VK_SUCCESS);
    engine::Mesh mesh;
    CHECK(!draw(state, mesh));
#ifdef _WIN32
    const auto hwnd = GetActiveWindow();
    CHECK(hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId());
    for (auto width : {594, 337}) {
        const auto old = state.target.extent.width;
        CHECK(SetWindowPos(hwnd, nullptr, 0, 0, width, 331, SWP_NOMOVE | SWP_NOZORDER));
        platform::poll_events(window.get());
        // Recreate the swapchain before sizing the exact edge geometry.
        CHECK(state.drawFrame() == VK_SUCCESS && state.target.extent.width != old);
        std::vector<engine::profile::Frame> tail;
        CHECK(state.drainProfiles(tail) == VK_SUCCESS && tail.size() == 1);
        CHECK(!draw(state, mesh));
    }
#endif
    CHECK(state.releaseAssets());
    for (const auto& slot : state.frames)
        CHECK(!slot.clusters.hierarchy.handle && !slot.clusters.lists.handle &&
              !slot.clusters.lights.handle);
}
