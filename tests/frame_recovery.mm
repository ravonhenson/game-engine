#include <iostream>
#include <memory>

#include "vulkan/state.h"

#define CHECK(...)                                                                         \
    do {                                                                                   \
        if (!(__VA_ARGS__)) {                                                              \
            std::cerr << "Recovery failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                                      \
        }                                                                                  \
    } while (false)

namespace {
// Fail after acquiring a real image and resetting a real fence. No work is
// submitted, so nothing can signal that fence on a subsequent frame.
VKAPI_ATTR VkResult VKAPI_CALL reject(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) {
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}
VKAPI_ATTR VkResult VKAPI_CALL loseDevice(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) {
    return VK_ERROR_DEVICE_LOST;
}

int test() {
    using namespace engine;
    std::unique_ptr<platform::Window, decltype(&platform::destroy_window)> window(
        platform::create_window(320, 200, "Submission recovery"), platform::destroy_window);
    CHECK(window);
    VulkanState state;
    CHECK(state.init(window.get(), true) == VK_SUCCESS);
    CHECK(state.profiler.enable(state.context.device) == VK_SUCCESS);
    const auto draws = state.assets.loadModel(ASSET_DIR "battlefield/footman.gltf");
    CHECK(draws.size() == 1);
    const InstanceModel model{draws.front(), draws.front(), 1, 1.28f, 20};
    const Instance unit{{0, 0, -4}};
    const InstanceScene scene{{&model, 1}, {&unit, 1}, {}, 0, Submission::GpuCull};
    auto draw            = [&] { return state.drawFrame({}, {}, {}, {}, nullptr, scene); };
    const auto& stats    = state.profiler.stats;
    const auto pipelines = stats.pipelines_created;
    const auto submit    = state.context.submit;
    CHECK(draw() == VK_SUCCESS);
    CHECK(stats.submitted == 1 && !stats.frame.previous_instances);

    for (int i = 0; i < 2; ++i) {
        const auto submitted = stats.submitted;
        const auto memory    = state.resources.allocations.live;
        state.context.submit = reject;
        CHECK(draw() == VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK(stats.submitted == submitted);
        CHECK(stats.frame.previous_instances && stats.frame.previous_instances->visible == 1);
        state.context.submit = submit;
        CHECK(draw() == VK_SUCCESS);
        CHECK(!stats.frame.previous_gpu_ms && !stats.frame.previous_instances);
        CHECK(stats.submitted == submitted + 1);
        CHECK(stats.pipelines_created == pipelines && state.resources.allocations.live == memory);
    }
    state.context.submit = loseDevice;
    CHECK(draw() == VK_ERROR_DEVICE_LOST);
    state.context.submit = submit;
    CHECK(draw() == VK_ERROR_DEVICE_LOST && stats.submitted == 3);
    return 0;
}
}  // namespace
int main() {
    @autoreleasepool {
        return test();
    }
}
