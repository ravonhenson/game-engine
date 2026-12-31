#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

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
// Reject a real recording after acquisition. No timeline value can be signalled by this call.
uint32_t rejectedBatches{};
uint64_t rejectedValue{};
VkCommandBuffer rejectedUpload{}, rejectedDraw{};
VKAPI_ATTR VkResult VKAPI_CALL reject(VkQueue, uint32_t count, const VkSubmitInfo2* batches,
                                       VkFence fence) {
    if (fence || !count || count > 2) return VK_ERROR_UNKNOWN;
    const auto& draw = batches[count - 1];
    if (draw.waitSemaphoreInfoCount != 1 || draw.signalSemaphoreInfoCount != 2 ||
        draw.commandBufferInfoCount != 1) return VK_ERROR_UNKNOWN;
    rejectedBatches = count;
    rejectedValue = draw.pSignalSemaphoreInfos[1].value;
    rejectedDraw = draw.pCommandBufferInfos->commandBuffer;
    if (count == 2) {
        if (batches->waitSemaphoreInfoCount || batches->commandBufferInfoCount != 1)
            return VK_ERROR_UNKNOWN;
        rejectedUpload = batches->pCommandBufferInfos->commandBuffer;
    }
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}
VKAPI_ATTR VkResult VKAPI_CALL loseDevice(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) {
    return VK_ERROR_DEVICE_LOST;
}

int textureBoundary(VulkanState& state) {
    using namespace engine;
    auto& r = state.resources;
    // Bind white at the final slot of one page and green at slot zero of
    // the next. Both objects share a mesh and otherwise identical material.
    while (r.resident().texture_sets < gpu::texturePageWidth)
        CHECK(r.bindTexture({}) == VK_SUCCESS);
    const auto green = assets::prepare_texture(1, 1, assets::TextureUse::color,
                                               std::vector<uint8_t>{0, 255, 0, 255}, false);
    CHECK(r.upload(std::make_shared<assets::TextureData>(green)) == VK_SUCCESS);
    CHECK(r.bindTexture({uint32_t(r.resident().images)}) == VK_SUCCESS);
    assets::Geometry quad;
    quad.vertices = {{{-.5f, -.5f, 0}, {0, 0, 1}},
                     {{.5f, -.5f, 0}, {0, 0, 1}},
                     {{.5f, .5f, 0}, {0, 0, 1}},
                     {{-.5f, .5f, 0}, {0, 0, 1}}};
    quad.indices  = {0, 1, 2, 0, 2, 3};
    Mesh mesh;
    CHECK(state.assets.setMesh(mesh, quad));
    std::array draws{Draw{mesh, {{gpu::texturePageWidth}, {1, 1, 1}}, {-.7f, 0, 0}},
                     Draw{mesh, {{gpu::texturePageWidth + 1}, {1, 1, 1}}, {.7f, 0, 0}}};
    for (auto& d : draws)
        d.material.unlit = true;
    const Camera camera{{0, 0, 4}, 0, 0, .05f, 100, 2};
    Lighting light;
    light.shadows  = false;
    light.geometry = GeometryMode::gpu;
    HdrImage image;
    CHECK(state.drawFrame(camera, draws, {}, light, nullptr, {}, &image) == VK_SUCCESS);
    auto channel = [&](float x, unsigned c) {
        const auto column = uint32_t(.5f * image.width + .25f * x * image.height);
        return image.rgba.at(4 * ((image.height / 2) * image.width + column) + c);
    };
    CHECK(channel(-.7f, 0) > .9f && channel(.7f, 0) < .01f && channel(.7f, 1) > .9f);
    const auto expected = image.rgba;
    light.geometry      = GeometryMode::reference;
    CHECK(state.drawFrame(camera, draws, {}, light, nullptr, {}, &image) == VK_SUCCESS);
    CHECK(image.rgba == expected);
    return 0;
}

int rejectedRays(VulkanState& state, const engine::Draw& draw) {
    using namespace engine;
    const auto submit = state.context.submit;
    const auto& stats = state.stats;
    const auto before = stats.submitted;
    ProbeRayCapture output;
    ProbeUpdateCapture volume;
    ProbeUpdate update{false,&volume};
    ProbeRayRequest request{{}, &output, &update};
    Lighting light;
    light.probe_rays = &request;
    auto frame = [&] { return state.drawFrame({}, {&draw, 1}, {}, light); };
    const auto& mesh = state.resources.mesh(draw.mesh);
    CHECK(!mesh.acceleration);
    state.context.submit = reject;
    CHECK(frame() == VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(output.hits.empty() && output.directions.empty() && output.placements.empty() &&
          stats.submitted == before);
    CHECK(!stats.probe_rays.probes && (!mesh.acceleration || !mesh.acceleration->ready));
    CHECK(!volume.volume && !state.probeHistory.current);
    state.context.submit = submit;
    CHECK(frame() == VK_SUCCESS && stats.submitted == before + 1);
    CHECK(stats.probe_rays.built_meshes == 1 && stats.probe_rays.built_top);
    CHECK(volume.volume && !stats.probe_rays.history_submission);
    CHECK(mesh.acceleration && mesh.acceleration->ready && output.hits.size() == 8 * 64 &&
          output.placements.size() == 8);
    CHECK(frame() == VK_SUCCESS && !stats.probe_rays.built_meshes);
    if (stats.frames_in_flight == 2) {
        CHECK(stats.probe_rays.built_top);
        const auto& a = *state.frames[0].rays;
        const auto& b = *state.frames[1].rays;
        CHECK(a.topBuffer().handle != b.topBuffer().handle && a.hits && a.hits == b.hits &&
              a.radiance && a.radiance == b.radiance &&
              a.placements.handle != b.placements.handle && a.objects.handle != b.objects.handle &&
              a.readback.handle != b.readback.handle && a.locations.handle != b.locations.handle);
    }
    CHECK(frame() == VK_SUCCESS && !stats.probe_rays.built_top);
    const auto saved=volume.volume;
    const auto accepted=stats.submitted;
    const auto current=state.probeHistory.current;
    CHECK(stats.probe_rays.history_submission==accepted-1 && state.probeHistory.feedback);
    update.feedback = update.classify = false;
    // Force growth on a rejected submission. The other slot must replace its
    // descriptor even if it later asks for exactly the original active range.
    std::weak_ptr oldHits = state.probeScratch.hits;
    std::weak_ptr oldRadiance = state.probeScratch.radiance;
    update.reserve_probes = 512;
    ++request.settings.grid.counts[0];
    state.context.submit=reject;
    CHECK(frame()==VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(stats.submitted==accepted && state.probeHistory.current==current &&
          volume.volume==saved && state.probeHistory.submission==accepted);
    state.context.submit=submit;
    CHECK(state.probeHistory.feedback && stats.probe_rays.feedback_enabled);
    CHECK(state.probeHistory.classified && stats.probe_rays.classified &&
          output.placements.size() == 8);
    update.feedback = update.classify = true;
    update.reserve_probes = 0;
    if (stats.frames_in_flight == 2) {
        CHECK(!oldHits.expired() && !oldRadiance.expired());
        CHECK(oldHits.lock() != state.probeScratch.hits &&
              oldRadiance.lock() != state.probeScratch.radiance);
    }
    --request.settings.grid.counts[0];
    CHECK(frame()==VK_SUCCESS && stats.probe_rays.history_submission==accepted);
    CHECK(state.probeHistory.current!=current && state.probeHistory.spare==current);
    CHECK(frame() == VK_SUCCESS && output.hits.size() == 8 * 64);
    CHECK(oldHits.expired() && oldRadiance.expired());
    if (stats.frames_in_flight == 2) CHECK(stats.probe_rays.descriptors_updated);
    request.settings.grid = ProbeGrid::around({}, 1, {3, 3, 3}, 3);
    CHECK(frame() == VK_SUCCESS);
    const auto anchor   = stats.submitted;
    const auto snapshot = state.probeHistory.tracked;
    const auto source   = volume.volume;
    request.settings.grid = ProbeGrid::around({1, 0, 0}, 1, {3, 3, 3}, 3);
    light.environment = 0;
    state.context.submit = reject;
    CHECK(frame() == VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(stats.submitted == anchor && state.probeHistory.tracked == snapshot &&
          state.probeHistory.settings.grid == source->grid() && volume.volume == source);
    state.context.submit = submit;
    CHECK(frame() == VK_SUCCESS && stats.probe_rays.history_submission == anchor &&
          stats.probe_rays.exposed == 9 && stats.probe_rays.global_change);
    CHECK(frame() == VK_SUCCESS && !stats.probe_rays.exposed && !stats.probe_rays.global_change);
    return 0;
}

int test(engine::profile::Detail detail, uint32_t slots) {
    using namespace engine;
    std::unique_ptr<platform::Window, decltype(&platform::destroy_window)> window(
        platform::create_window(320, 200, "Submission recovery"), platform::destroy_window);
    CHECK(window);
    VulkanState state;
    const bool rays = detail == profile::Detail::cpu;
    CHECK(state.init(window.get(), true, nullptr, true, slots, true, rays) == VK_SUCCESS);
    CHECK(rays || !state.stats.ray_queries);
    CHECK(state.profiler.enable(state.context.device, detail) == VK_SUCCESS);
    // Repeating the same request is safe. A mode change needs a different query pool.
    CHECK(state.profiler.enable(state.context.device, detail) == VK_SUCCESS);
    CHECK(state.profiler.enable(state.context.device, profile::Detail::frame) ==
          VK_ERROR_INITIALIZATION_FAILED);
    const auto draws = state.assets.loadModel(ASSET_DIR "battlefield/footman.gltf");
    CHECK(draws.size() == 1);
    CHECK(state.assets.loadTexture(ASSET_DIR "gatehouse/ashlar.png").id);
    // Simulate a driver without native BC support and include the expanded
    // mip chain in the submission that will be rejected and retried below.
    const auto before = state.resources.textureMemory;
    const auto compressed = assets::prepare_texture(7,5,assets::TextureUse::color,
                                                      std::vector<uint8_t>(7*5*4,255),true);
    CHECK(compressed.encoding == assets::Encoding::bc1);
    state.resources.bcSupported = false;
    CHECK(state.resources.upload(std::make_shared<assets::TextureData>(compressed)) == VK_SUCCESS);
    const auto after = state.resources.textureMemory;
    CHECK(after.compressed_images == before.compressed_images &&
          after.payload_bytes == before.payload_bytes + (7*5 + 3*2 + 1)*4);
    const auto pending = state.resources.resident();
    CHECK(pending.images && state.resources.uploadsPending);
    const InstanceModel model{draws.front(), draws.front(), 1, 1.28f, 20};
    const Instance unit{{0, 0, -4}};
    const InstanceScene scene{{&model, 1}, {&unit, 1}, {}, 0, Submission::GpuCull};
    auto draw            = [&] { return state.drawFrame({}, {}, {}, {}, nullptr, scene); };
    const auto& stats    = state.stats;
    const auto pipelines = stats.pipelines_created;
    const auto submit    = state.context.submit;
    // Rejected work must leave the upload data intact for the next recording.
    state.context.submit = reject;
    CHECK(draw() == VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(stats.frames_in_flight == slots && !stats.frame.completed_submission);
    CHECK(rejectedBatches == 2 && rejectedValue == 1 && rejectedUpload != rejectedDraw);
    CHECK(rejectedUpload == state.frames[0].commands.upload &&
          rejectedDraw == state.frames[0].commands.graphics && !state.frames[0].commands.submission);
    CHECK(stats.submitted == 0 && state.resources.uploads.batches == 0 &&
          state.resources.uploadsPending);
    state.context.submit = submit;
    CHECK(draw() == VK_SUCCESS);
    CHECK(stats.submitted == 1 && !stats.frame.previous_instances && !stats.frame.previous_shadows);
    CHECK(!state.resources.uploadsPending && state.resources.uploads.batches == 1 &&
          state.resources.uploads.meshes == pending.meshes &&
          state.resources.uploads.images == pending.images);
    CHECK(state.frames[0].data.stagingCapacity != 0);
    for (uint32_t i = 1; i < slots; ++i) {
        CHECK(draw() == VK_SUCCESS);
        CHECK(!stats.frame.completed_submission && !stats.frame.previous_instances &&
              !stats.frame.previous_gpu_ms && !stats.frame.previous_shadows);
        CHECK(state.frames[i].commands.submission == i + 1);
    }
    CHECK(draw() == VK_SUCCESS);
    CHECK(stats.frame.completed_submission == 1);
    CHECK(!state.frames[0].data.stagingCapacity && state.resources.uploads.batches == 1);

    for (int i = 0; i < 2; ++i) {
        const auto submitted = stats.submitted;
        const auto memory    = state.resources.allocations.live;
        state.context.submit = reject;
        CHECK(draw() == VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK(stats.submitted == submitted && rejectedValue == submitted + 1 && rejectedBatches == 1);
        CHECK(rejectedDraw == state.frames[submitted % slots].commands.graphics);
        CHECK(stats.frame.completed_submission == submitted + 1 - slots);
        CHECK(stats.frame.previous_instances && stats.frame.previous_instances->visible == 1);
        if (detail == profile::Detail::cpu) {
            CHECK(!stats.frame.previous_gpu_ms && !stats.frame.previous_shadows);
        } else {
            CHECK(stats.frame.previous_shadows && stats.frame.previous_shadows->count == 1);
            CHECK(stats.frame.previous_shadows->cascades[0].draws == 1);
            CHECK(!stats.timestamp_bits || stats.frame.previous_shadows->gpu_ms);
        }
        state.context.submit = submit;
        CHECK(draw() == VK_SUCCESS);
        CHECK(!stats.frame.previous_gpu_ms && !stats.frame.previous_instances &&
              !stats.frame.previous_shadows);
        CHECK(stats.submitted == submitted + 1 && !stats.frame.completed_submission);
        CHECK(stats.pipelines_created == pipelines && state.resources.allocations.live == memory);
    }
    // Rebuild the attachments with every slot in use. Older results must stay in order.
    const auto beforeResize = stats.submitted;
    const auto extent = state.target.extent;
    const auto live = state.resources.allocations.live;
#ifdef _WIN32
    HWND hwnd = GetActiveWindow();
    CHECK(hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId());
    ShowWindow(hwnd, SW_MINIMIZE);
    platform::poll_events(window.get());
    CHECK(draw() == VK_SUCCESS);
    CHECK(state.drawFrame({}, {}, {}, {}, "minimized.png") == VK_ERROR_OUT_OF_DATE_KHR);
    CHECK(stats.submitted == beforeResize && !stats.frame.completed_submission);
    ShowWindow(hwnd, SW_RESTORE);
    CHECK(SetWindowPos(hwnd, nullptr, 0, 0, 520, 360, SWP_NOMOVE | SWP_NOZORDER));
    platform::poll_events(window.get());
#else
    // render_smoke drives native window sizes on macOS. Invalidate the cached extent here.
    state.target.extent = {1, 1};
#endif
    for (uint32_t i = 0; i < slots; ++i) {
        CHECK(draw() == VK_SUCCESS);
        CHECK(stats.frame.completed_submission == beforeResize + i + 1 - slots);
        CHECK(stats.frame.previous_instances && stats.frame.previous_instances->visible == 1);
    }
#ifdef _WIN32
    int width{}, height{};
    platform::framebuffer_size(window.get(), width, height);
    CHECK(state.target.extent.width == uint32_t(width) && state.target.extent.height == uint32_t(height));
    CHECK(state.target.extent.width != extent.width && state.target.extent.height != extent.height);
#else
    CHECK(state.target.extent.width == extent.width && state.target.extent.height == extent.height);
#endif
    CHECK(state.resources.allocations.live == live && stats.pipelines_created == pipelines);
    if (slots == 2) {
        const auto& a = state.frames[0];
        const auto& b = state.frames[1];
        CHECK(a.commands.graphics != b.commands.graphics && a.commands.upload != b.commands.upload);
        CHECK(a.data.camera.handle != b.data.camera.handle && a.data.frameSet != b.data.frameSet);
        CHECK(a.instances.set != b.instances.set);
        auto distinct = [](const gpu::Image* x, const gpu::Image* y) {
            return x && y && x->handle && y->handle && x->handle != y->handle;
        };
        const auto& left  = a.data.targets;
        const auto& right = b.data.targets;
        CHECK(distinct(left.shadow, right.shadow) && distinct(left.depth, right.depth));
        CHECK(distinct(left.hdr, right.hdr) && distinct(left.resolved, right.resolved));
    }

    // Retire a generated mesh after a real upload. A completion from an older slot
    // must leave it allocated, even if the driver already finished the upload.
    assets::Geometry geometry;
    geometry.vertices.resize(3);
    geometry.indices = {0, 1, 2};
    Mesh mesh;
    CHECK(state.assets.setMesh(mesh, geometry));
    CHECK(draw() == VK_SUCCESS);
    const auto withMesh = state.resources.allocations.live;
    CHECK(state.assets.releaseMesh(mesh));
    state.resources.freeRetired(stats.submitted - 1);
    CHECK(state.resources.allocations.live == withMesh);
    CHECK(state.context.wait(stats.submitted) == VK_SUCCESS);
    state.resources.freeRetired(stats.submitted);
    CHECK(state.resources.allocations.live + 1 == withMesh);

    if (stats.gpu_geometry) {
        Lighting light;
        light.geometry = GeometryMode::predict;
        auto predict   = [&] { return state.drawFrame({}, {}, {}, light, nullptr, scene); };
        CHECK(predict() == VK_SUCCESS && !state.graph.inspect().previous_depth);
        const auto accepted        = stats.submitted;
        const auto submittedBuffer = state.graph.prediction().buffer;
        CHECK(submittedBuffer && state.graph.prediction().submission == accepted);
        // Replacing a partially filled descriptor page cannot invalidate the
        // current slot. A rejected resize cannot publish a new history buffer.
        CHECK(state.assets.loadTexture(ASSET_DIR "battlefield/coral.png").id);
        light.render_scale   = .75f;
        state.context.submit = reject;
        CHECK(predict() == VK_ERROR_OUT_OF_HOST_MEMORY);
        CHECK(stats.submitted == accepted && state.graph.prediction().buffer == submittedBuffer);
        state.context.submit = submit;
        light.render_scale   = 1;
        CHECK(predict() == VK_SUCCESS && state.graph.inspect().previous_depth == accepted);
        CHECK(state.graph.prediction().buffer == submittedBuffer);
        if (slots == 2) {
            const auto& left  = state.frames[0].geometry;
            const auto& right = state.frames[1].geometry;
            CHECK(left.table.handle != right.table.handle);
            CHECK(left.early.args.handle != right.early.args.handle);
            CHECK(left.late.selected.handle != right.late.selected.handle);
        }
        CHECK(predict() == VK_SUCCESS && state.graph.inspect().previous_depth == accepted + 1);
        CHECK(draw() == VK_SUCCESS && !state.graph.prediction().buffer);
    }

    if (stats.gpu_geometry && slots == 2 && detail == profile::Detail::cpu) {
        // Automatic mode must retain the direct path if a combined table is too large.
        std::vector<Draw> repeated(128, draws.front());
        const auto limit                = state.resources.maxStorageBytes;
        state.resources.maxStorageBytes = 4096;
        CHECK(state.drawFrame({}, repeated) == VK_SUCCESS);
        CHECK(!state.frames[(stats.submitted - 1) % slots].geometry.enabled);
        state.resources.maxStorageBytes = limit;
        CHECK(state.drawFrame({}, repeated) == VK_SUCCESS);
        CHECK(state.frames[(stats.submitted - 1) % slots].geometry.enabled);
    }
    if (stats.indexed_textures && slots == 2 && detail == profile::Detail::shadows)
        CHECK(textureBoundary(state) == 0);
    if (stats.ray_queries) CHECK(rejectedRays(state, draws.front()) == 0);
    const auto last = stats.submitted;
    state.context.submit = loseDevice;
    CHECK(draw() == VK_ERROR_DEVICE_LOST);
    state.context.submit = submit;
    CHECK(draw() == VK_ERROR_DEVICE_LOST && stats.submitted == last);
    return 0;
}
}  // namespace
int main() {
#ifdef __OBJC__
    @autoreleasepool
#endif
    {
        for (uint32_t slots : {1u, 2u}) {
            if (test(engine::profile::Detail::cpu, slots)) return 1;
            if (test(engine::profile::Detail::shadows, slots)) return 1;
        }
        return 0;
    }
}
