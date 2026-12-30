// The same VkImage holds red and later blue. A green image overlaps both.
// Copy all three logical results to the CPU and repeat with rotated bindings.
#include <array>
#include <iostream>
#include <memory>
#include <vector>

#include "vulkan/state.h"

#define CHECK(...)                                                                               \
    do {                                                                                         \
        if (!(__VA_ARGS__)) {                                                                    \
            std::cerr << "Transient storage check failed at " << __LINE__ << " " << #__VA_ARGS__ \
                      << "\n";                                                                   \
            return 1;                                                                            \
        }                                                                                        \
    } while (false)

using namespace engine::graph;

int exercise(VulkanState& state) {
    Graph graph;
    constexpr Description desc{Format::hdr, 64, 64};
    std::array<ResourceId, 3> color, pixels;
    std::array<gpu::Buffer, 3> results;
    auto& r = state.resources;
    for (uint32_t i = 0; i < 3; ++i) {
        color[i] = graph.resource("color" + std::to_string(i), Lifetime::transient, desc);
        pixels[i] =
            graph.resource("copy" + std::to_string(i), Lifetime::external, {Format::buffer});
        CHECK(r.makeReadback(results[i], 8) == VK_SUCCESS);
    }
    auto read = [&](uint32_t i) {
        return graph.pass("read" + std::to_string(i),
                          {{color[i], Access::transferRead}, {pixels[i], Access::transferWrite}});
    };
    graph.pass("red", {{color[0], Access::colorWrite}});
    graph.pass("green", {{color[1], Access::colorWrite}});
    const auto firstRead = read(0);
    graph.pass("blue", {{color[2], Access::colorWrite}}, false, {firstRead});
    read(1);
    read(2);
    graph.pass("host",
               {{pixels[0], Access::hostRead},
                {pixels[1], Access::hostRead},
                {pixels[2], Access::hostRead}},
               true);
    const auto plan = graph.compile();
    CHECK(plan && plan.steps.size() == 7 && plan.transients.size() == 2);
    CHECK(plan.unaliased_bytes == 3 * 64 * 64 * 8 && plan.transient_bytes == 2 * 64 * 64 * 8);
    CHECK(plan.steps[3].barriers.front().before == Access::transferRead);
    std::vector<gpu::BarrierBatch> batches;
    for (const auto& step : plan.steps)
        batches.emplace_back(plan, step);
    gpu::TargetPool pool;
    auto view = [&](ResourceId id) { return pool[plan.resources[index(id)].physical]; };
    std::vector<gpu::GraphBinding> bindings(plan.resources.size());
    const auto allocations = r.allocations.count;
    const auto cmd         = state.frames[0].commands.graphics;
    for (uint32_t frame = 0; frame < 3; ++frame) {
        CHECK(pool.bind(r, state.target.format, plan) == VK_SUCCESS && pool.count() == 2);
        CHECK(view(color[0])->handle == view(color[2])->handle);
        CHECK(view(color[0])->handle != view(color[1])->handle);
        CHECK(r.allocations.count == allocations + 2);
        CHECK(pool.bytes() == view(color[0])->size + view(color[1])->size);
        for (uint32_t i = 0; i < 3; ++i) {
            bindings[index(color[i])].image   = view(color[i])->handle;
            bindings[index(pixels[i])].buffer = results[(i + frame) % 3].handle;
        }

        CHECK(vkResetCommandBuffer(cmd, 0) == VK_SUCCESS);
        const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd, &begin) == VK_SUCCESS);
        for (size_t i = 0; i < plan.steps.size(); ++i) {
            const auto& step = plan.steps[i];
            batches[i].record(cmd, bindings);
            const auto [id, access] = step.uses.front();
            if (access == Access::colorWrite) {
                VkRenderingAttachmentInfo attachment{
                    .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                    .imageView   = view(id)->view,
                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
                    .storeOp     = VK_ATTACHMENT_STORE_OP_STORE};
                const auto channel = id == color[0] ? 0 : id == color[1] ? 1 : 2;
                attachment.clearValue.color.float32[channel] = 1.f;
                const VkRenderingInfo info{.sType      = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                           .renderArea = {{0, 0}, {desc.width, desc.height}},
                                           .layerCount = 1,
                                           .colorAttachmentCount = 1,
                                           .pColorAttachments    = &attachment};
                vkCmdBeginRendering(cmd, &info);
                vkCmdEndRendering(cmd);
            } else if (access == Access::transferRead) {
                const VkBufferImageCopy copy{
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .imageExtent      = {1, 1, 1}};
                vkCmdCopyImageToBuffer(cmd, view(id)->handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       bindings[index(step.uses.back().resource)].buffer, 1, &copy);
            }
        }
        CHECK(vkEndCommandBuffer(cmd) == VK_SUCCESS);
        const VkCommandBufferSubmitInfo buffer{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cmd};
        const VkSubmitInfo2 submit{.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                   .commandBufferInfoCount = 1,
                                   .pCommandBufferInfos    = &buffer};
        CHECK(vkQueueSubmit2(r.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS);
        CHECK(vkQueueWaitIdle(r.queue) == VK_SUCCESS);
        for (uint32_t i = 0; i < 3; ++i) {
            const auto memory = results[(i + frame) % 3].memory;
            void* data        = nullptr;
            CHECK(vkMapMemory(r.device, memory, 0, 8, 0, &data) == VK_SUCCESS);
            const auto* rgba = static_cast<const uint16_t*>(data);
            bool correct     = true;
            for (uint32_t channel = 0; channel < 4; ++channel)
                correct &= rgba[channel] == (channel == i ? 0x3c00 : 0);  // FP16 1.0 or 0.0
            vkUnmapMemory(r.device, memory);
            CHECK(correct);
        }
    }
    // Changing render scale must not churn a fixed-size shadow atlas.
    Plan scaled;
    scaled.transients = {{{Format::depth, 128, 128}}, {{Format::hdr, 32, 32}}};
    pool.trim(scaled);
    CHECK(pool.count() == 0 && pool.bytes() == 0);
    CHECK(pool.bind(r, state.target.format, scaled) == VK_SUCCESS);
    const auto atlas  = pool[0]->handle;
    const auto before = r.allocations.count;
    for (uint32_t width : {24, 48, 32}) {
        scaled.transients[1].description.width = width;
        pool.trim(scaled);
        CHECK(pool.count() == 1);
        CHECK(pool.bind(r, state.target.format, scaled) == VK_SUCCESS);
        CHECK(pool[0]->handle == atlas && pool[1]->extent.width == width);
        CHECK(pool.bytes() == pool[0]->size + pool[1]->size);
    }
    CHECK(r.allocations.count == before + 3);
    return 0;
}

int triangle() {
    std::unique_ptr<platform::Window, decltype(&platform::destroy_window)> window(
        platform::create_window(320, 200, "Graph triangle"), platform::destroy_window);
    CHECK(window);
    VulkanState state;
    CHECK(state.init(window.get(), false) == VK_SUCCESS);
    CHECK(state.profiler.enable(state.context.device, engine::profile::Detail::graph) ==
          VK_SUCCESS);
    CHECK(state.profiler.preparePasses(state.context.device, 0, 64) == VK_SUCCESS);
    for (uint32_t i = 0; i < 3; ++i) {
        CHECK(state.drawFrame() == VK_SUCCESS);
        const auto info = state.graph.inspect();
        CHECK(info.submission == i + 1 && info.plan.steps.size() == 2);
        CHECK(info.plan.steps[0].name == "Triangle" && info.plan.steps[1].name == "Present");
        CHECK(info.plan.resources.size() == 1 && info.plan.transients.empty());
        CHECK(!info.pooled_bytes && !info.history_bytes && !info.peak_bytes);
        if (i == 2) CHECK(state.stats.frame.previous_passes.size() == 2);
    }
    return 0;
}

int main() {
    CHECK(!triangle());
    std::unique_ptr<platform::Window, decltype(&platform::destroy_window)> window(
        platform::create_window(320, 200, "Transient storage"), platform::destroy_window);
    CHECK(window);
    VulkanState state;
    CHECK(state.init(window.get(), true) == VK_SUCCESS);
    const auto initial = state.resources.allocations;
    CHECK(!exercise(state));
    CHECK(state.resources.allocations.live == initial.live &&
          state.resources.allocations.bytes == initial.bytes);
    return 0;
}
