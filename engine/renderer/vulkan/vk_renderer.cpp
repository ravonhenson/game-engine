#include "vulkan/vk_renderer.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <thread>

#include "vulkan/check.h"
#include "vulkan/passes.h"
#include "vulkan/state.h"

namespace {
// Convert all binary16 encodings, including subnormals and non-finite values.
// A bad shader must remain visible to the linear-image comparison.
float fromHalf(uint16_t h) {
    const uint32_t sign     = uint32_t(h & 0x8000) << 16;
    const uint32_t exponent = (h >> 10) & 31, mantissa = h & 1023;
    if (exponent == 0) return (sign ? -1.f : 1.f) * float(mantissa) * 0x1p-24f;
    const uint32_t e = exponent == 31 ? 255 : exponent + 112;
    return std::bit_cast<float>(sign | (e << 23) | (mantissa << 13));
}

VkResult beginCommands(VkCommandBuffer cmd) {
    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK_TRY(vkResetCommandBuffer(cmd, 0));
    return vkBeginCommandBuffer(cmd, &begin);
}
}  // namespace

VulkanState::~VulkanState() {
    auto device = context.device;
    if (!device) return;
    vkDeviceWaitIdle(device);
    profiler.clear(device);
    pipelines.clear(device);
    target.clear(device);
    for (auto& slot : frames)
        slot.instances.clear(device);
    geometryPipelines.clear(device);
    clusterPipelines.clear(device);
    culling.clear(device);
    resources.clear();
    // Context is the first member, so the device outlives all its resources.
}

VkResult VulkanState::init(platform::Window* window, bool scene, const assets::Panorama* panorama,
                           bool validation, uint32_t frameCount, bool indexedTextures,
                           bool probeRays) {
    if (!frameCount || frameCount > frames.size()) return VK_ERROR_INITIALIZATION_FAILED;
    stats.frames_in_flight = frameCount;
    scene_                 = scene;
    VK_TRY(context.init(window, scene, stats, validation, probeRays));
    for (uint32_t i = 0; i < frameCount; ++i)
        VK_TRY(context.allocate(frames[i].commands));
    if (scene) {
        stats.indexed_textures = stats.indexed_textures && indexedTextures;
        resources.rayQueries   = stats.ray_queries;
        resources.physical     = context.physicalDevice;
        resources.device       = context.device;
        resources.queue        = context.queue;
        VK_TRY(resources.init(frames.front().commands.upload, frameCount, panorama,
                              stats.indexed_textures));
        if (stats.ray_queries) {
            if (rayPipeline.init(context.device, context.physicalDevice, resources.frameLayout) ==
                VK_SUCCESS)
                stats.pipelines_created += 5;
            else
                resources.rayQueries = stats.ray_queries = false;
        }
        VK_TRY(culling.init(context.device));
        VK_TRY(clusterPipelines.init(context.device, frameCount));
        if (stats.gpu_geometry) {
            VK_TRY(geometryPipelines.init(context.device, frameCount, culling));
            stats.pipelines_created += 2;
        }
        for (uint32_t i = 0; i < frameCount; ++i) {
            VK_TRY(resources.initFrame(frames[i].data));
            VK_TRY(frames[i].instances.init(resources, culling));
        }
        stats.pipelines_created += 3;
    }
    return rebuild();
}

VkResult VulkanState::rebuild() {
    auto device = context.device;
    // Keep the target stale until every dependency has been recreated. A failed
    // rebuild must never send a retry to a partially initialized swapchain.
    target.stale = true;
    if (target.handle) {
        VK_TRY(vkDeviceWaitIdle(device));
        target.clear(device);
    }
    const auto frameCount = stats.frames_in_flight;
    VK_TRY(target.init(context, scene_, frameCount));
    if (graph.resize(target.extent, target.format))
        for (auto& slot : frames)
            slot.data.targets = {};
    if (pipelines.format != target.format) {
        pipelines.clear(device);
        VK_TRY(pipelines.init(device, target.format, scene_, resources, culling, stats));
    }
    target.stale = false;
    return VK_SUCCESS;
}

bool VulkanState::releaseAssets() {
    if (context.wait(stats.submitted) != VK_SUCCESS || !assets.release()) return false;
    graph.clear();
    stats.probe_rays    = {};
    localShadows        = {};
    stats.local_shadows = {};
    probeHistory        = {};
    probeScratch        = {};
    motion              = {};
    for (auto& slot : frames) {
        slot.data.targets = {};
        slot.data.resetStaging();
        slot.data.localAtlas.reset();
        if (slot.data.probes && resources.bindProbes(slot.data, {}) != VK_SUCCESS) return false;
        slot.clusters.release();
        slot.geometry.release();
        slot.rays.reset();
    }
    return true;
}

VkResult VulkanState::drainProfiles(std::vector<engine::profile::Frame>& completed) {
    if (terminal_ != VK_SUCCESS) return terminal_;
    if (!profiler.enabled()) return VK_ERROR_INITIALIZATION_FAILED;
    // The next reusable slot is the oldest. Skip unused and already consumed slots.
    for (uint32_t i = 0; i < stats.frames_in_flight; ++i) {
        const auto index = (nextSlot() + i) % stats.frames_in_flight;
        if (!profiler.pending(index)) continue;
        auto& slot = frames[index];
        engine::profile::Frame result;
        VK_TRY(context.wait(slot.commands.submission));
        VK_TRY(profiler.collect(context.device, index, slot.instances, slot.clusters, slot.geometry,
                                result));
        VK_TRY(slot.data.collectProbeCounts(result));
        completed.push_back(result);
    }
    return VK_SUCCESS;
}

VkResult VulkanState::drawFrame(const engine::Camera& camera, std::span<const engine::Draw> draws,
                                engine::PointLight light, const engine::Lighting& lighting,
                                const char* capture, const engine::InstanceScene& population,
                                engine::HdrImage* hdr, engine::TemporalImage* temporal) {
    if (terminal_ != VK_SUCCESS) return terminal_;
    auto result = render(camera, draws, light, lighting, capture, population, hdr, temporal);
    profiler.finish();
    if (result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_SURFACE_LOST_KHR) terminal_ = result;
    return result;
}

VkResult VulkanState::render(const engine::Camera& camera, std::span<const engine::Draw> draws,
                             engine::PointLight light, const engine::Lighting& lighting,
                             const char* capture, const engine::InstanceScene& population,
                             engine::HdrImage* hdr, engine::TemporalImage* temporal) {
    auto& frame       = stats.frame;
    frame             = {};
    const bool timing = profiler.enabled();
    if (lighting.probe_rays && (!scene_ || !stats.ray_queries)) return VK_ERROR_FEATURE_NOT_PRESENT;
    const auto* request = lighting.probe_rays;
    const auto* update  = request ? request->update : nullptr;
    if (update && lighting.probes) return VK_ERROR_INITIALIZATION_FAILED;
    // Temporal continuity can compare snapped grids before preparing ray work.
    if (update) {
        try {
            request->settings.grid.size();
        } catch (const std::invalid_argument&) {
            return VK_ERROR_INITIALIZATION_FAILED;
        }
    }
    const bool rayCapture = request && (request->readback || (update && update->readback));
    const auto device     = context.device;
    int width, height;
    platform::framebuffer_size(context.window, width, height);
    if (width <= 0 || height <= 0) {
        if (capture || hdr || temporal || rayCapture) return VK_ERROR_OUT_OF_DATE_KHR;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        return VK_SUCCESS;
    }
    if (target.stale || width != int(target.extent.width) || height != int(target.extent.height))
        VK_TRY(rebuild());

    const bool taa = scene_ && lighting.antialiasing && lighting.temporal_aa;
    if (temporal && !taa) return VK_ERROR_FEATURE_NOT_PRESENT;
    const auto scale = [&](uint32_t n) {
        return std::max(1u, uint32_t(std::round(n * lighting.render_scale)));
    };
    const VkExtent2D renderSize{scale(target.extent.width), scale(target.extent.height)};
    const VkDeviceSize internalBytes = VkDeviceSize(renderSize.width) * renderSize.height * 8;
    gpu::Buffer readback, linear, diagnostics;
    if (temporal) {
        VK_TRY(resources.makeReadback(
            diagnostics,
            internalBytes + VkDeviceSize(target.extent.width) * target.extent.height * 8));
    }
    if (hdr) {
        if (!scene_) return VK_ERROR_FEATURE_NOT_PRESENT;
        VK_TRY(resources.makeReadback(linear, internalBytes));
    }
    if (capture) {
        if (!target.canCapture) return VK_ERROR_FEATURE_NOT_PRESENT;
        VK_TRY(resources.makeReadback(
            readback, VkDeviceSize(target.extent.width) * target.extent.height * 4));
    }
    const bool driven =
        scene_ && gpu::GeometryFrame::requested(lighting, draws, population, stats.gpu_geometry);
    const bool needDepth = driven && (lighting.geometry == engine::GeometryMode::hiz ||
                                      lighting.geometry == engine::GeometryMode::predict);
    const auto rayDraws  = draws;
    std::vector<engine::Draw> selected;
    auto prepareHistory = [&](bool useGpu) {
        if (!useGpu &&
            std::ranges::any_of(draws, [](const auto& d) { return d.lod.has_value(); })) {
            selected.assign(draws.begin(), draws.end());
            for (auto& draw : selected) {
                if (!draw.lod) continue;
                const auto center =
                    engine::affine::point(draw.matrix(), resources.mesh(draw.mesh).center);
                const auto delta = center + camera.position * -1.f;
                if (engine::dot(delta, delta) >= draw.lod->distance * draw.lod->distance) {
                    draw.mesh                      = draw.lod->mesh;
                    draw.motion.previous_positions = {};
                }
                draw.lod.reset();
            }
            draws = selected;
        }

        return motion.prepare(resources, camera, lighting, target.extent, renderSize, draws,
                              population, graph.temporalPrevious(lighting));
    };
    if (scene_) {
        // Assemble CPU history while the GPU may still own the next writable slot.
        engine::profile::Scope timer(timing, frame.instances_ms);

        VK_TRY(prepareHistory(driven));
    }
    // Slot selection follows successful submissions, independent of swapchain image order.
    const uint32_t slot                                               = nextSlot();
    auto& [commands, data, instances, clusters, geometry, rayStorage] = frames[slot];
    {
        engine::profile::Scope timer(timing, frame.fence_ms);
        VK_TRY(context.wait(commands.submission));
    }
    if (data.transientStaging) data.resetStaging();
    resources.freeRetired(commands.submission);
    gpu::RayFrame* rays = nullptr;
    if (lighting.probe_rays) {
        engine::profile::Scope timer(timing, frame.instances_ms);
        if (!rayStorage) rayStorage = std::make_unique<gpu::RayFrame>(rayPipeline, probeScratch);
        rays = rayStorage.get();
        // Reject unsupported geometry and oversized grids before acquiring an image.
        VK_TRY(rays->prepare(resources, rayDraws, population, *request, probeHistory, light,
                             lighting));
        if (rays->stats.classified && profiler.timesPasses())
            VK_TRY(rays->profilePlacements(resources, data));
    } else if (rayStorage)
        rayStorage->releaseUpdate();
    if (scene_)
        VK_TRY(resources.bindProbes(data, lighting.probes, update ? rays->volume : nullptr));
    uint32_t imageIndex = 0;
    VkResult acquired;
    {
        engine::profile::Scope timer(timing, frame.acquire_ms);
        acquired = target.acquire(device, slot, imageIndex);
    }
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR)
        return capture || hdr || temporal || rayCapture ? acquired : rebuild();
    if (acquired != VK_SUBOPTIMAL_KHR) VK_TRY(acquired);

    if (timing) {
        // Observe the timeline without waiting for the preceding slot. This distinguishes
        // an available second slot from one actually used while older work is pending.
        uint64_t completed{};
        VK_TRY(vkGetSemaphoreCounterValue(device, context.completed, &completed));
        frame.outstanding_at_prepare = static_cast<uint32_t>(stats.submitted - completed);
        engine::profile::Scope timer(true, frame.instances_ms);
        VK_TRY(profiler.collect(device, slot, instances, clusters, geometry, frame));
        VK_TRY(data.collectProbeCounts(frame));
    }
    geometry.reset(timing && scene_, draws.size(), population.instances.size());
    {
        engine::profile::Scope timer(timing, frame.record_ms);
        if (scene_) {
            auto standard = [&](const engine::Draw& draw) {
                return draw.material.alpha.mode == engine::AlphaMode::blend ||
                       pipelines.standardCoverage(draw, lighting);
            };
            const bool known =
                (!needDepth && !taa && lighting.points.empty() && lighting.spots.empty() &&
                 lighting.light_mode == engine::LightMode::automatic) ||
                (pipelines.effects.size() == 1 &&
                 pipelines.effects.front().program.surface.empty()) ||
                (std::ranges::all_of(draws, standard) &&
                 (population.instances.empty() ||
                  std::ranges::all_of(population.models, [&](const auto& m) {
                      return standard(m.near_mesh) && standard(m.far_mesh);
                  })));
            VK_TRY(localShadows.prepare(resources, camera, light, lighting, draws, population));
            VK_TRY(clusters.prepare(resources, renderSize, camera, lighting, localShadows, known,
                                    profiler.timesPasses(), needDepth));
        }
    }
    if (scene_) {
        const float aspect = float(target.extent.width) / target.extent.height;
        engine::profile::Scope timer(timing, frame.instances_ms);
        if (driven) {
            VK_TRY(instances.prepareActors(resources, population));
            const auto prepared = geometry.prepare(
                resources, geometryPipelines, pipelines, slot, instances, population, draws,
                lighting, camera, aspect, renderSize, motion.uniforms,
                taa ? std::span<const gpu::MotionWord>(motion.words)
                    : std::span<const gpu::MotionWord>{},
                clusters, graph.prediction(), localShadows);
            if (prepared == VK_ERROR_FEATURE_NOT_PRESENT &&
                lighting.geometry == engine::GeometryMode::automatic) {
                // A combined table can exceed maxStorageBufferRange even if
                // the separate original streams still fit. Redo any ordinary
                // LOD selection before preparing the direct motion records.
                geometry.reset(timing, draws.size(), population.instances.size());
                VK_TRY(prepareHistory(false));
            } else
                VK_TRY(prepared);
        }
        if (!geometry.enabled) {
            const bool reference = lighting.geometry == engine::GeometryMode::reference;
            VK_TRY(instances.prepare(resources, population, camera,
                                     motion.uniforms.visibility(camera, aspect, taa),
                                     lighting.shadow_passes() + localShadows.count(), reference));
            if (taa) VK_TRY(instances.prepareMotion(resources, motion.words));
        }
    }
    {
        engine::profile::Scope timer(timing, frame.record_ms);
        if (taa)
            motion.finish(lighting, light, pipelines.effects.front().program.surface.empty(),
                          localShadows.stats.updated != 0);
        const bool history = scene_ && pipelines.effects[lighting.effect.slot].program.history;
        VK_TRY(graph.prepare(resources, data, instances, target, slot, imageIndex, readback, linear,
                             diagnostics, clusters, geometry, motion.uniforms, lighting, scene_,
                             history, rays, localShadows));
        VK_TRY(profiler.preparePasses(device, slot, graph.steps().size()));
        if (scene_) {
            const float aspect = float(target.extent.width) / target.extent.height;
            VK_TRY(resources.updateCamera(data.camera, camera, aspect, light, lighting,
                                          data.targets.previous != nullptr, clusters.uniforms,
                                          motion.uniforms, update ? rays : nullptr,
                                          localShadows.uniforms));
            clusters.bind(resources, data, clusterPipelines, slot);
        }
    }
    if (resources.uploadsPending) {
        engine::profile::Scope timer(timing, frame.upload_record_ms);
        VK_TRY(beginCommands(commands.upload));
        profiler.begin(commands.upload, slot);
        VK_TRY(resources.recordUploads(commands.upload, data));
        if (resources.uploadsPending) profiler.endUpload(commands.upload);
        VK_TRY(vkEndCommandBuffer(commands.upload));
    }
    {
        engine::profile::Scope timer(timing, frame.record_ms);
        VK_TRY(beginCommands(commands.graphics));
        if (!resources.uploadsPending) profiler.begin(commands.graphics, slot);
        gpu::Passes passes{
            commands.graphics, target,   pipelines, resources, data,   instances, geometry,
            clusterPipelines,  clusters, profiler,  lighting,  camera, scene_,    overlay,
            localShadows,      rays};
        passes.record(graph, imageIndex, draws, readback.handle, linear.handle, diagnostics.handle);
        profiler.end(commands.graphics);
        VK_TRY(vkEndCommandBuffer(commands.graphics));
        if (timing) {
            instances.setDrawCount(passes.drawCount);
            geometry.setDrawCount(passes.drawCount);
        }
    }
    const uint64_t submission = stats.submitted + 1;
    {
        engine::profile::Scope timer(timing, frame.submit_ms);
        VK_TRY(target.submit(context, commands, slot, imageIndex, submission,
                             resources.uploadsPending));
    }
    // Commit the slot only after the queue accepts both batches. Profiling is optional.
    commands.submission   = submission;
    stats.submitted       = submission;
    const auto priorBytes = resources.uploads.bytes;
    resources.submitted(submission, data);
    data.hasProbeCounts = rays && rays->counting();
    if (rays) rays->submitted();
    if (update)
        rays->publish(probeHistory, submission);
    else
        probeHistory = {};
    stats.probe_rays = rays ? rays->stats : engine::profile::ProbeRayStats{};
    graph.submitted(submission, slot, geometry.snapshot);
    if (scene_) {
        motion.submitted(submission);
        localShadows.submitted();
        stats.local_shadows = localShadows.stats;
    }
    profiler.submitted(submission, resources.uploads.bytes - priorBytes);

    VkResult presented;
    {
        engine::profile::Scope timer(timing, frame.present_ms);
        presented = target.present(context.queue, imageIndex);
    }
    profiler.presented();
    bool saved = true;
    if (capture || hdr || temporal || rayCapture) VK_TRY(context.wait(submission));
    if (request && request->readback) VK_TRY(rays->read(*request->readback));
    if (update && update->readback) VK_TRY(rays->readUpdate(*update->readback));
    auto decode = [](engine::HdrImage& out, VkExtent2D extent, const uint16_t* data) {
        out.width  = extent.width;
        out.height = extent.height;
        out.rgba.resize(size_t(extent.width) * extent.height * 4);
        std::transform(data, data + out.rgba.size(), out.rgba.begin(), fromHalf);
    };
    if (hdr) {
        void* mapped = nullptr;
        VK_TRY(vkMapMemory(device, linear.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
        decode(*hdr, renderSize, static_cast<const uint16_t*>(mapped));
        vkUnmapMemory(device, linear.memory);
    }
    if (temporal) {
        void* mapped = nullptr;
        VK_TRY(vkMapMemory(device, diagnostics.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
        const auto* data = static_cast<const uint16_t*>(mapped);
        decode(temporal->motion, renderSize, data);
        decode(temporal->result, target.extent, data + temporal->motion.rgba.size());
        vkUnmapMemory(device, diagnostics.memory);
    }
    if (capture) {
        void* pixels = nullptr;
        VK_TRY(vkMapMemory(device, readback.memory, 0, VK_WHOLE_SIZE, 0, &pixels));
        saved = platform::save_bgra(capture, target.extent.width, target.extent.height, pixels);
        vkUnmapMemory(device, readback.memory);
    }
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR ||
        (presented == VK_SUCCESS && acquired == VK_SUBOPTIMAL_KHR)) {
        VK_TRY(rebuild());
    } else {
        VK_TRY(presented);
    }
    return saved ? VK_SUCCESS : VK_ERROR_UNKNOWN;
}

Renderer::Renderer()  = default;
Renderer::~Renderer() = default;

VkResult renderer_init(Renderer& renderer, platform::Window* window) {
    if (!window || renderer.state) return VK_ERROR_INITIALIZATION_FAILED;
    auto state = std::make_unique<VulkanState>();
    VK_TRY(state->init(window, false));
    renderer.state = std::move(state);
    return VK_SUCCESS;
}

VkResult renderer_draw_frame(Renderer& renderer) {
    if (!renderer.state) return VK_ERROR_INITIALIZATION_FAILED;
    return renderer.state->drawFrame();
}

void renderer_shutdown(Renderer& renderer) {
    renderer.state.reset();
}
