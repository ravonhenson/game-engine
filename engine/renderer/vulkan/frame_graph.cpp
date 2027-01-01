#include "vulkan/frame_graph.h"

#include <algorithm>
#include <iostream>

#include "vulkan/check.h"
#include "vulkan/ray_queries.h"

namespace gpu {
using namespace engine::graph;

namespace {
VkResult create(Resources& r, Image& image, VkFormat surface, Description d,
                bool transfer = false) {
    const bool depth  = d.format == Format::depth;
    const auto format = depth                          ? VK_FORMAT_D32_SFLOAT
                        : d.format == Format::hdr      ? hdrFormat
                        : d.format == Format::metadata ? metadataFormat
                        : d.format == Format::mask     ? confidenceFormat
                                                       : surface;
    const auto attachment =
        depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    VkImageUsageFlags usage = attachment | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (transfer) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return r.makeImage(image, {d.width, d.height}, format, usage);
}

struct State {
    VkPipelineStageFlags2 stage{};
    VkAccessFlags2 access{};
    VkImageLayout layout{};
};

State state(Access a, bool depth) {
    using enum Access;
    switch (a) {
        case undefined: return {};
        case acquired: return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT};
        case colorWrite:
            return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        case depthWrite:
            return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        case depthRead:
            return {
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        case sample:
        case computeSample:
            return {a == sample ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                                : VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                          : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        case transferRead:
            return {VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
        case present:
            return {VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
        case uniformRead:
            return {VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_UNIFORM_READ_BIT};
        case computeRead:
            return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
        case computeWrite:
            return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
        case fragmentRead:
            return {VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
        case vertexRead:
            return {VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
        case indirectRead:
            return {VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT};
        case transferWrite:
            return {VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};
        case accelerationInput:
            return {VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_ACCESS_2_SHADER_READ_BIT};
        case accelerationWrite:
            return {VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR};
        case rayQueryRead:
            return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR};
        case hostRead: return {VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT};
    }
    return {};
}
}  // namespace

// On internal resolution changes keep fixed-size images (e.g. the shadow
// atlas), but release obsolete extents before allocating their replacements.
void TargetPool::trim(const Plan& plan) {
    bound_.clear();
    std::erase_if(images_, [&](const Entry& e) {
        if (std::ranges::find(plan.transients, e.spec.description, &TransientImage::description) !=
            plan.transients.end())
            return false;
        bytes_ -= e.image->size;
        return true;
    });
}

VkResult TargetPool::bind(Resources& r, VkFormat format, const Plan& plan) {
    bound_.clear();
    for (auto d : plan.transients) {
        // Capturing linear pixels should reuse the same HDR target as normal frames.
        if (d.description.format == Format::hdr) d.transfer_source = true;
        const auto match = std::ranges::find_if(images_, [&](const Entry& e) {
            return e.format == format && e.spec == d &&
                   std::ranges::find(bound_, e.image.get()) == bound_.end();
        });
        if (match != images_.end()) {
            bound_.push_back(match->image.get());
            continue;
        }
        auto image = std::make_unique<Image>();
        VK_TRY(create(r, *image, format, d.description, d.transfer_source));
        bytes_ += image->size;
        bound_.push_back(image.get());
        images_.push_back({d, format, std::move(image)});
    }
    return VK_SUCCESS;
}

FrameGraph::Program FrameGraph::compile(Key key, const Image& env) const {
    using enum Access;
    using enum Lifetime;
    using enum Source;
    Program program;
    Graph graph;
    auto resource = [&](Source source, const char* name, Lifetime lifetime, Description description,
                        Access initial = undefined) {
        program.sources.push_back(source);
        return graph.resource(name, lifetime, description, initial);
    };
    auto input = [&](Source source, const char* name, Access initial) {
        return resource(source, name, persistent, {Format::buffer}, initial);
    };
    auto pass = [&](Operation op, const char* name, std::vector<Use> uses, bool sink = false) {
        program.ops.push_back(op);
        graph.pass(name, std::move(uses), sink);
    };
    const Description display{Format::surface, extent_.width, extent_.height};
    const Description internal{Format::surface, key.width, key.height};
    const Description color{Format::hdr, key.width, key.height};
    const auto output = resource(window, "Swapchain", external, display, acquired);
    std::vector<Use> finish{{output, Access::present}};
    if (key.scene) {
        const auto frame = input(camera, "Camera and lights", uniformRead);
        const auto sky   = resource(Source::environment, "Environment", persistent,
                                    {Format::hdr, env.extent.width, env.extent.height}, sample);
        const auto table =
            key.lights ? input(lightTable, "Local lights", fragmentRead) : ResourceId::invalid;
        // The previous submission can still be reading the alternate volume.
        // The slot wait covers earlier uses, including the preceding fragment pass.
        const auto probes = key.probes ? input(probeVolume, "Diffuse probes",
                                               key.update ? computeRead : fragmentRead)
                                       : ResourceId::invalid;
        const auto joints =
            key.poses ? input(poses, "Joint palette", vertexRead) : ResourceId::invalid;
        if (key.rayDispatch) {
            auto deformed = ResourceId::invalid;
            if (key.poses) {
                deformed = input(rayPositions, "Posed probe vertices",
                                 key.raySkin ? undefined : computeRead);
                if (key.raySkin)
                    pass(Operation::skinProbes, "Skin probe geometry",
                         {{joints, computeRead}, {deformed, computeWrite}});
            }
            const auto top =
                input(rayTop, "Probe TLAS", key.acceleration ? undefined : rayQueryRead);
            if (key.acceleration) {
                // Bottom levels and scratch reuse are private to this build. The
                // query pass consumes the resulting top-level structure.
                const auto placements = input(rayInstances, "Probe instances", accelerationInput);
                std::vector<Use> build{{placements, accelerationInput}, {top, accelerationWrite}};
                if (key.poses) build.push_back({deformed, accelerationInput});
                pass(Operation::buildAcceleration, "Build probe hierarchy", std::move(build));
            }
            const auto materials = input(rayObjects, "Probe surfaces", computeRead);
            const auto locations = key.classify
                                       ? input(probeLocations, "Probe placements", undefined)
                                       : ResourceId::invalid;
            if (key.classify) {
                std::vector<Use> survey{
                    {top, rayQueryRead}, {materials, computeRead}, {locations, computeWrite}};
                if (key.poses) survey.push_back({deformed, computeRead});
                pass(Operation::placeProbes, "Classify probes", std::move(survey));
            }
            // Include the preceding submission's compute reads and writes.
            // Hits also hold the direction tail read through a device address.
            // Diagnostic transfer reads finish synchronously before returning.
            const auto hits = input(rayHits, "Probe hits", computeWrite);
            std::vector<Use> trace{
                {top, rayQueryRead}, {materials, computeRead}, {hits, computeWrite}};
            if (key.poses) trace.push_back({deformed, computeRead});
            if (key.classify) trace.push_back({locations, computeRead});
            pass(Operation::traceProbes, "Trace probe rays", std::move(trace),
                 !key.rayReadback && !key.update);
            if (key.update) {
                const auto maps     = input(rayMaterials, "Probe materials", computeRead);
                const auto radiance = input(rayRadiance, "Probe radiance", computeWrite);
                std::vector<Use> shade{{top, rayQueryRead},     {materials, computeRead},
                                       {maps, computeRead},     {hits, computeRead},
                                       {frame, uniformRead},    {sky, computeSample},
                                       {radiance, computeWrite}};
                if (key.lights) shade.push_back({table, computeRead});
                if (key.classify) shade.push_back({locations, computeRead});
                if (key.poses) {
                    shade.push_back({joints, computeRead});
                    shade.push_back({deformed, computeRead});
                }
                // The most recently submitted volume may still be in flight. Make
                // its writes visible before the first read, then reuse that same
                // resource for the temporal blend. The output is the other volume.
                const auto prior = key.probeHistory ? input(previousVolume,
                                                            "Previous diffuse probes", computeWrite)
                                                    : ResourceId::invalid;
                if (key.feedback) shade.push_back({prior, computeRead});
                pass(Operation::lightProbes, "Light probe hits", std::move(shade));
                std::vector<Use> blend{{frame, uniformRead},
                                       {hits, computeRead},
                                       {radiance, computeRead},
                                       {probes, computeWrite}};
                if (key.probeHistory) blend.push_back({prior, computeRead});
                if (key.classify) blend.push_back({locations, computeRead});
                pass(Operation::blendProbes, "Blend probe volume", std::move(blend));
                if (key.probeCounts) {
                    const auto out = input(probeCountReadback, "Probe state counts", undefined);
                    pass(Operation::readProbeCounts, "Read probe counts",
                         {{locations, transferRead}, {out, transferWrite}});
                    finish.push_back({out, hostRead});
                }
                if (key.updateReadback) {
                    const auto out = input(volumeCapture, "Probe lighting diagnostics", undefined);
                    pass(Operation::readUpdate, "Read probe lighting",
                         {{radiance, transferRead}, {probes, transferRead}, {out, transferWrite}});
                    finish.push_back({out, hostRead});
                }
            }
            if (key.rayReadback) {
                const auto out = input(rayCapture, "Probe diagnostics", undefined);
                std::vector<Use> reads{{hits, transferRead}, {out, transferWrite}};
                if (key.classify) reads.push_back({locations, transferRead});
                pass(Operation::readRays, "Read probe hits", std::move(reads));
                finish.push_back({out, hostRead});
            }
        }
        const auto atlas =
            resource(shadow, "Shadow atlas", transient, {Format::depth, shadowSize, shadowSize});
        const auto z =
            resource(depth, "Scene depth", transient, {Format::depth, key.width, key.height});
        const auto target = resource(hdr, "Scene HDR", key.history ? history : transient, color,
                                     key.recycled ? sample : undefined);
        std::vector<Use> inputs{{frame, uniformRead}};
        ResourceId drawArgs = ResourceId::invalid, lateArgs = ResourceId::invalid;
        ResourceId objectsId = ResourceId::invalid;
        std::vector<Use> visibility;
        std::vector<Use> colorGeometry;
        auto build = [&](bool second, ResourceId hierarchy = ResourceId::invalid) {
            const auto votes = input(second ? lateMasks : masks,
                                     second ? "Current visibility" : "Visibility masks", undefined);
            const auto idsOut = input(second ? lateSelected : selected,
                                      second ? "Visible objects" : "Selected objects", undefined);
            auto& commands = second ? lateArgs : drawArgs;
            commands       = input(second ? lateDrawBuffer : drawBuffer,
                             second ? "Visible commands" : "Draw commands", undefined);
            auto cull = visibility;
            cull.push_back({votes, computeWrite});
            if (second)
                cull.push_back({hierarchy, computeRead});
            else if (key.priorDepth)
                cull.push_back(
                    {input(previousDepth, "Previous depth pyramid", transferWrite), computeRead});
            pass(second ? Operation::occlusion : Operation::visibility,
                 second ? "Geometry occlusion" : "Geometry visibility", std::move(cull));
            pass(second ? Operation::compactDraws : Operation::buildDraws,
                 second ? "Build visible draws" : "Build indirect draws",
                 {{objectsId, computeRead},
                  {votes, computeRead},
                  {idsOut, computeWrite},
                  {commands, computeWrite}});
            auto& dest = second ? colorGeometry : inputs;
            dest.push_back({idsOut, vertexRead});
            dest.push_back({commands, indirectRead});
        };
        if (key.driven) {
            objectsId         = input(objects, "Geometry and materials", computeRead);
            const auto params = input(visibilityParams, "Visibility parameters", uniformRead);
            inputs.push_back({objectsId, vertexRead});
            visibility = {{objectsId, computeRead}, {params, uniformRead}};
            if (key.instances) {
                const auto items = input(population, "Instances", computeRead);
                inputs.push_back({items, vertexRead});
                visibility.push_back({items, computeRead});
                if (key.poses) inputs.push_back({joints, vertexRead});
            }
            if (key.occlusion) colorGeometry = inputs;
            build(false);
        } else if (key.instances) {
            const auto items = input(population, "Instances", vertexRead);
            const auto visible =
                input(ids, "Instance indices", key.compute ? undefined : vertexRead);
            inputs.push_back({items, vertexRead});
            inputs.push_back({visible, vertexRead});
            if (key.poses) inputs.push_back({joints, vertexRead});
            if (key.indirect)
                drawArgs =
                    input(arguments, "Indirect commands", key.compute ? undefined : indirectRead);
            if (key.compute) {
                const auto volumes = input(bounds, "Culling bounds", computeRead);
                pass(Operation::cull, "Instance cull",
                     {{items, computeRead},
                      {volumes, computeRead},
                      {visible, computeWrite},
                      {drawArgs, computeWrite}});
                finish.push_back({drawArgs, hostRead});
            }
        }
        auto casters = inputs;
        casters.push_back({atlas, depthWrite});
        pass(Operation::shadows, "Shadows", std::move(casters));
        auto local = ResourceId::invalid;
        if (key.localSize) {
            // The previous submission ended by sampling this same image.
            // A new atlas is cleared, an existing one loads unchanged tiles.
            local = resource(localAtlas, "Local shadow atlas", persistent,
                             {Format::depth, key.localSize, key.localSize},
                             key.localCached ? sample : undefined);
            if (key.localUpdate) {
                auto localCasters = inputs;
                localCasters.push_back({local, depthWrite});
                pass(Operation::localShadows, "Local shadows", std::move(localCasters));
            }
        }
        auto motionInputs = key.taa ? inputs : std::vector<Use>{};
        if (key.instances && !key.driven)
            inputs.push_back({input(identities, "Model IDs", vertexRead), vertexRead});
        if (key.indirect) inputs.push_back({drawArgs, indirectRead});
        ResourceId vectors = ResourceId::invalid, surfaces = ResourceId::invalid,
                   mask = ResourceId::invalid;
        std::vector<Use> blended;
        if (key.taa) {
            vectors  = resource(velocity, "Motion and depth", transient, color);
            surfaces = resource(tags, "Surface correspondence", transient,
                                {Format::metadata, key.width, key.height});
            if (key.indirect) motionInputs.push_back({drawArgs, indirectRead});
            if (!key.driven)
                motionInputs.push_back(
                    {input(motionData, "Previous transforms and poses", vertexRead), vertexRead});
            if (key.transparency) blended = motionInputs;
            motionInputs.push_back({z, key.reuseDepth ? depthWrite : depthRead});
            motionInputs.push_back({vectors, colorWrite});
            motionInputs.push_back({surfaces, colorWrite});
        }
        auto pre = z;
        if (key.taa && key.reuseDepth) {
            // Standard opaque and masked coverage needs only one geometry submission.
            pass(Operation::motion, "Depth and motion", std::move(motionInputs));
        } else if (key.clustered || key.occlusion || key.reuseDepth) {
            // Custom fragments may discard or replace depth. In a mixed frame
            // only standard coverage contributes to Hi-Z. The final pass can
            // then clear and reuse the same physical image for its own depth.
            if (!key.reuseDepth)
                pre = resource(prepass, "Occluder depth", transient,
                               {Format::depth, key.width, key.height});
            auto geometry = inputs;
            geometry.push_back({pre, depthWrite});
            pass(Operation::depth, "Depth prepass", std::move(geometry));
        }
        auto hz = ResourceId::invalid;
        if (key.clustered || key.occlusion) {
            hz = input(pyramid, "Depth pyramid", undefined);
            pass(Operation::pyramid, "Depth pyramid", {{pre, depthRead}, {hz, computeWrite}});
        }
        if (key.occlusion) {
            // Always retest the full input, including items omitted by the prediction.
            build(true, hz);
            inputs = std::move(colorGeometry);
            if (key.transparency) blended = inputs;
            if (key.taa && !key.reuseDepth) {
                motionInputs = inputs;
                motionInputs.insert(
                    motionInputs.end(),
                    {{z, depthRead}, {vectors, colorWrite}, {surfaces, colorWrite}});
            }
            if (key.predict) {
                // Two logical versions of one persistent buffer. The pyramid
                // depends on the early read, so this copy may safely overwrite it.
                const auto save = input(currentDepth, "Next depth pyramid",
                                        key.priorDepth ? computeRead : undefined);
                pass(Operation::saveDepth, "Save depth pyramid",
                     {{hz, transferRead}, {save, transferWrite}}, true);
            }
        }
        if (key.geometryStats) {
            const auto stats = input(geometryReadback, "Draw counts", undefined);
            std::vector<Use> reads{{drawArgs, transferRead}, {stats, transferWrite}};
            if (key.occlusion) reads.push_back({lateArgs, transferRead});
            pass(Operation::geometryStats, "Geometry stats", std::move(reads));
            finish.push_back({stats, hostRead});
        }
        if (key.clustered) {
            const auto lists = input(clusterLists, "Cluster lists", undefined);
            std::vector<Use> assign{{frame, uniformRead}, {hz, computeRead}, {lists, computeWrite}};
            if (key.lights) assign.push_back({table, computeRead});
            pass(Operation::clusters, "Light assignment", std::move(assign));
            inputs.push_back({lists, fragmentRead});
            if (key.clusterStats) {
                const auto counts = input(clusterCounts, "Cluster count readback", undefined);
                pass(Operation::clusterCounts, "Cluster stats",
                     {{lists, transferRead}, {counts, transferWrite}});
                finish.push_back({counts, hostRead});
            }
        }
        if (key.lights) inputs.push_back({table, fragmentRead});
        if (key.probes) inputs.push_back({probes, fragmentRead});
        if (key.shadows) inputs.push_back({atlas, sample});
        if (key.localSize) inputs.push_back({local, sample});
        inputs.push_back({sky, sample});
        inputs.push_back({target, colorWrite});
        inputs.push_back({z, key.reuseDepth ? depthRead : depthWrite});
        pass(Operation::scene, "Scene", std::move(inputs));

        if (key.linear) {
            const auto pixels = resource(hdrReadback, "Linear pixels", external, {Format::buffer});
            pass(Operation::hdrCapture, "HDR capture",
                 {{target, transferRead}, {pixels, transferWrite}});
            finish.push_back({pixels, hostRead});
        }
        if (key.taa && !key.reuseDepth)
            pass(Operation::motion, "Motion vectors", std::move(motionInputs));
        if (key.transparency) {
            mask = resource(confidence, "Transparency confidence", transient,
                            {Format::mask, key.width, key.height});
            blended.push_back({z, depthRead});
            blended.push_back({vectors, sample});
            blended.push_back({surfaces, sample});
            blended.push_back({mask, colorWrite});
            pass(Operation::transparency, "Transparency confidence", std::move(blended));
        }
        const bool intermediate =
            key.aa || key.width != extent_.width || key.height != extent_.height;
        const auto ldr =
            intermediate ? resource(resolved, "Resolved color", transient, internal) : output;
        std::vector<Use> resolveInputs{{frame, uniformRead},
                                       {sky, sample},
                                       {target, sample},
                                       {z, key.reuseDepth || key.taa ? depthRead : sample},
                                       {ldr, colorWrite}};
        if (key.previous)
            resolveInputs.push_back(
                {resource(previous, "Previous HDR", history, color, sample), sample});
        pass(Operation::resolve, "Resolve", std::move(resolveInputs));
        if (key.taa) {
            const Description full{Format::hdr, extent_.width, extent_.height};
            const Description idsFormat{Format::metadata, extent_.width, extent_.height};
            const auto prior  = key.temporalRecycled ? sample : undefined;
            const auto result = resource(filtered, "Temporal color", history, full, prior);
            const auto meta =
                resource(metadata, "Temporal identity and depth", history, idsFormat, prior);
            std::vector<Use> inputsTaa{{frame, uniformRead}, {ldr, sample},
                                       {vectors, sample},    {surfaces, sample},
                                       {result, colorWrite}, {meta, colorWrite}};
            if (key.transparency) inputsTaa.push_back({mask, sample});
            if (key.temporalPrevious) {
                inputsTaa.push_back(
                    {resource(previousColor, "Previous temporal color", history, full, sample),
                     sample});
                inputsTaa.push_back({resource(previousMetadata, "Previous identity and depth",
                                              history, idsFormat, sample),
                                     sample});
            }
            pass(Operation::temporal, "Temporal AA", std::move(inputsTaa));
            if (key.diagnostics) {
                const auto pixels =
                    resource(temporalReadback, "Temporal pixels", external, {Format::buffer});
                pass(Operation::temporalCapture, "Temporal capture",
                     {{vectors, transferRead}, {result, transferRead}, {pixels, transferWrite}});
                finish.push_back({pixels, hostRead});
            }
            // Leave both outputs readable by the next submission. Presentation
            // and overlays never modify the history used for reprojection.
            pass(Operation::temporalPresent, "Temporal presentation",
                 {{frame, uniformRead},
                  {vectors, sample},
                  {result, sample},
                  {meta, sample},
                  {output, colorWrite}});
        } else if (intermediate)
            pass(Operation::antialias, key.aa ? "Spatial AA" : "Upscale",
                 {{frame, uniformRead}, {ldr, sample}, {output, colorWrite}});
    } else {
        pass(Operation::scene, "Triangle", {{output, colorWrite}});
    }
    if (key.capture) {
        const auto pixels = resource(readback, "Readback", external, {Format::buffer});
        pass(Operation::capture, "Capture", {{output, transferRead}, {pixels, transferWrite}});
        finish.push_back({pixels, hostRead});
    }
    pass(Operation::present, "Present", std::move(finish), true);
    program.plan = graph.compile();
    for (const auto& step : program.plan.steps)
        program.barriers.emplace_back(program.plan, step);
    return program;
}

bool FrameGraph::resize(VkExtent2D extent, VkFormat format) {
    if (extent_.width == extent.width && extent_.height == extent.height && format_ == format)
        return false;
    clear();
    extent_ = extent;
    format_ = format;
    return true;
}

void FrameGraph::clear() {
    invalidate();
    destination_  = 0;
    history_      = {};
    retained_     = {};
    temporal_     = {};
    temporalDest_ = 0;
    poolExtent_   = {};
    pools_        = {};
    last_ = current_ = nullptr;
    programs_.clear();
    const auto peak    = report_.peak_bytes;
    report_            = {};
    report_.peak_bytes = peak;
}

VkResult FrameGraph::prepare(Resources& r, FrameResources& frame, const Instancing& instances,
                             const Swapchain& target, uint32_t slot, uint32_t image,
                             const Buffer& capture, const Buffer& linear, const Buffer& diagnostics,
                             const ClusterFrame& clusters, const GeometryFrame& geometry,
                             const TemporalUniforms& temporal, const engine::Lighting& lighting,
                             bool scene, bool history, const RayFrame* rays,
                             const LocalShadows& local) {
    frame.localAtlas   = local.atlas();
    const auto streams = instances.streams();
    auto& dest         = history_[destination_];
    const auto& prior  = history_[destination_ ^ 1];
    const VkExtent2D render =
        scene ? VkExtent2D{uint32_t(temporal.jitter[2]), uint32_t(temporal.jitter[3])} : extent_;
    auto matches = [&](const History& h) {
        return h.image && h.image->extent.width == render.width &&
               h.image->extent.height == render.height;
    };
    const bool taa           = scene && lighting.antialiasing && lighting.temporal_aa;
    auto& nextTemporal       = temporal_[temporalDest_];
    const auto& lastTemporal = temporal_[temporalDest_ ^ 1];
    jitterX_                 = temporal.jitter[0];
    jitterY_                 = temporal.jitter[1];
    currentShading_          = shading(lighting);
    key_                     = {.scene         = scene,
                                .shadows       = scene && lighting.shadows,
                                .aa            = scene && lighting.antialiasing,
                                .capture       = capture.handle != VK_NULL_HANDLE,
                                .instances     = geometry.actors || streams.items != nullptr,
                                .indirect      = streams.commands != nullptr,
                                .compute       = streams.volumes != nullptr,
                                .poses         = geometry.skinned || streams.palette != nullptr,
                                .driven        = geometry.enabled,
                                .occlusion     = geometry.occlusion,
                                .predict       = geometry.predicts(),
                                .priorDepth    = geometry.usesHistory(),
                                .geometryStats = geometry.enabled && geometry.measured,
                                .history       = history,
                                .previous     = history && historySubmission_ && continuous(lighting) && matches(prior),
                                .recycled     = history && dest.written && matches(dest),
                                .lights       = !lighting.points.empty() || !lighting.spots.empty(),
                                .probes       = bool(lighting.probes) || (rays && rays->stats.updated),
                                .reuseDepth   = clusters.reuseDepth,
                                .clustered    = clusters.active(),
                                .clusterStats = clusters.measured,
                                .linear       = linear.handle != VK_NULL_HANDLE,
                                .rayDispatch  = rays != nullptr,
                                .raySkin      = rays && rays->stats.skinned_vertices,
                                .acceleration = rays && rays->stats.built_top,
                                .rayReadback  = rays && rays->stats.readback,
                                .update       = rays && rays->stats.updated,
                                .classify     = rays && rays->stats.classified,
                                .probeCounts  = rays && rays->counting(),
                                .probeHistory = rays && rays->stats.history_submission,
                                .feedback     = rays && rays->stats.history_submission && rays->stats.feedback_enabled,
                                .updateReadback   = rays && rays->stats.update_readback,
                                .taa              = taa,
                                .temporalPrevious = taa && temporal.has(TemporalUniforms::hasHistory),
                                .temporalRecycled = taa && nextTemporal.written,
                                .diagnostics      = diagnostics.handle != VK_NULL_HANDLE,
                                .transparency     = taa && temporal.has(TemporalUniforms::transparentLayers),
                                .width            = render.width,
                                .height           = render.height,
                                .localSize        = frame.localAtlas ? frame.localAtlas->extent.width : 0,
                                .localUpdate      = local.count() != 0,
                                .localCached      = local.initialized()};
    // Dynamic scale can produce many distinct extents. Bound the CPU cache
    // while retaining the last accepted inspection until a new submit succeeds.
    if (programs_.size() >= 64 && !programs_.contains(key_)) {
        auto victim = programs_.begin();
        if (&victim->second == last_) ++victim;
        programs_.erase(victim);
    }

    auto [it, newPlan] = programs_.try_emplace(key_);
    if (newPlan) it->second = compile(key_, r.environment);
    current_         = &it->second;
    const auto& plan = current_->plan;
    if (!plan) {
        std::cerr << "Invalid render graph: " << plan.error << '\n';
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto& pool = pools_[slot];
    auto& size = poolExtent_[slot];
    if (size.width != render.width || size.height != render.height) {
        // This slot has passed its timeline wait. Other slots may still use
        // their own old-size transients and shared application history.
        pool.trim(plan);
        size          = render;
        frame.targets = {};
    }
    retained_[slot] = {};
    VK_TRY(pool.bind(r, format_, plan));
    activeBytes_ = 0;
    for (uint32_t i = 0; i < plan.transients.size(); ++i)
        activeBytes_ += pool[i]->size;
    if (history && !matches(dest)) {
        auto next = std::make_shared<Image>();
        VK_TRY(create(r, *next, format_, {Format::hdr, render.width, render.height}, true));
        dest          = {std::move(next), false};
        frame.targets = {};
    }
    if (history) retained_[slot] = {dest.image, key_.previous ? prior.image : nullptr};
    if (taa && !nextTemporal.color) {
        auto filtered = std::make_unique<Image>(), metadata = std::make_unique<Image>();
        VK_TRY(create(r, *filtered, format_, {Format::hdr, extent_.width, extent_.height}, true));
        VK_TRY(create(r, *metadata, format_, {Format::metadata, extent_.width, extent_.height}));
        nextTemporal = {std::move(filtered), std::move(metadata), false};
    }

    bindings_.resize(plan.resources.size());
    FrameTargets targets;
    for (size_t i = 0; i < plan.resources.size(); ++i) {
        const auto& resource = plan.resources[i];
        auto& binding        = bindings_[i];
        binding              = {};
        if (resource.first == unused) continue;
        const Image* view    = resource.physical != unused ? pool[resource.physical] : nullptr;
        const Buffer* stream = nullptr;
        switch (current_->sources[i]) {
            case Source::window: binding.image = target.images[image]; break;
            case Source::camera: stream = &frame.camera; break;
            case Source::environment: view = &r.environment; break;
            case Source::shadow: targets.shadow = view; break;
            case Source::localAtlas: targets.localAtlas = view = frame.localAtlas.get(); break;
            case Source::depth:
                if (key_.reuseDepth) targets.prepass = view;
                targets.depth = view;
                break;
            case Source::prepass: targets.prepass = view; break;
            case Source::lightTable: stream = &clusters.lights; break;
            case Source::rayPositions: stream = &rays->positions; break;
            case Source::rayTop: stream = &rays->topBuffer(); break;
            case Source::rayInstances: stream = &rays->placements; break;
            case Source::rayObjects: stream = &rays->objects; break;
            case Source::rayHits: stream = rays->hits.get(); break;
            case Source::probeLocations: stream = &rays->locations; break;
            case Source::probeCountReadback: stream = &frame.probeCounts; break;
            case Source::rayCapture: stream = &rays->readback; break;
            case Source::rayMaterials: stream = &rays->materials; break;
            case Source::rayRadiance: stream = rays->radiance.get(); break;
            case Source::previousVolume: stream = &rays->previous->buffer; break;
            case Source::volumeCapture: stream = &rays->updateReadback; break;
            case Source::probeVolume: stream = &frame.probes->buffer; break;
            case Source::pyramid: stream = &clusters.hierarchy; break;
            case Source::clusterLists: stream = &clusters.lists; break;
            case Source::clusterCounts: stream = &clusters.counts; break;
            case Source::hdrReadback: stream = &linear; break;
            case Source::hdr:
                if (history) view = dest.image.get();
                targets.hdr = view;
                break;
            case Source::resolved: targets.resolved = view; break;
            case Source::previous:
                targets.previous = view = history_[destination_ ^ 1].image.get();
                break;
            case Source::readback: stream = &capture; break;
            case Source::objects: stream = &geometry.table; break;
            case Source::visibilityParams: stream = &geometry.params; break;
            case Source::masks: stream = &geometry.early.visibility; break;
            case Source::selected: stream = &geometry.early.selected; break;
            case Source::drawBuffer: stream = &geometry.early.args; break;
            case Source::lateMasks: stream = &geometry.late.visibility; break;
            case Source::lateSelected: stream = &geometry.late.selected; break;
            case Source::lateDrawBuffer: stream = &geometry.late.args; break;
            case Source::previousDepth:
            case Source::currentDepth: stream = geometry.snapshot.buffer.get(); break;
            case Source::geometryReadback: stream = &geometry.readback; break;
            case Source::population: stream = &instances.actors(); break;
            case Source::ids: stream = streams.ids; break;
            case Source::arguments: stream = streams.commands; break;
            case Source::poses: stream = &instances.palette(); break;
            case Source::bounds: stream = streams.volumes; break;
            case Source::identities: stream = streams.modelIds; break;
            case Source::confidence: targets.confidence = view; break;
            case Source::motionData: stream = &instances.motion; break;
            case Source::velocity: targets.motion = view; break;
            case Source::tags: targets.tags = view; break;
            case Source::filtered: targets.filtered = view = nextTemporal.color.get(); break;
            case Source::metadata: targets.metadata = view = nextTemporal.metadata.get(); break;
            case Source::previousColor:
                targets.previousColor = view = lastTemporal.color.get();
                break;
            case Source::previousMetadata:
                targets.previousMetadata = view = lastTemporal.metadata.get();
                break;
            case Source::temporalReadback: stream = &diagnostics; break;
        }
        if (view) binding = {view->handle, {}, view->size};
        if (stream) binding = {{}, stream->handle, stream->size};
        if (!binding.image && !binding.buffer) return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (scene) r.bindFrame(frame, targets);
    return VK_SUCCESS;
}

BarrierBatch::BarrierBatch(const Plan& plan, const Step& step) {
    for (auto [id, before, after] : step.barriers) {
        const auto format = plan.resources[index(id)].description.format;
        const bool depth  = format == Format::depth;
        const auto from = state(before, depth), to = state(after, depth);
        if (format == Format::buffer) {
            bufferIds_.push_back(index(id));
            buffers_.push_back({.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
                                .srcStageMask        = from.stage,
                                .srcAccessMask       = from.access,
                                .dstStageMask        = to.stage,
                                .dstAccessMask       = to.access,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .size                = VK_WHOLE_SIZE});
        } else {
            imageIds_.push_back(index(id));
            images_.push_back(
                {.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                 .srcStageMask        = from.stage,
                 .srcAccessMask       = from.access,
                 .dstStageMask        = to.stage,
                 .dstAccessMask       = to.access,
                 .oldLayout           = from.layout,
                 .newLayout           = to.layout,
                 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                 .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                 .subresourceRange    = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                  : VK_IMAGE_ASPECT_COLOR_BIT),
                                         0, 1, 0, 1}});
        }
    }
}
void BarrierBatch::record(VkCommandBuffer cmd, std::span<const GraphBinding> bindings) {
    if (images_.empty() && buffers_.empty()) return;
    for (size_t i = 0; i < images_.size(); ++i)
        images_[i].image = bindings[imageIds_[i]].image;
    for (size_t i = 0; i < buffers_.size(); ++i)
        buffers_[i].buffer = bindings[bufferIds_[i]].buffer;
    const VkDependencyInfo info{.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                .bufferMemoryBarrierCount = static_cast<uint32_t>(buffers_.size()),
                                .pBufferMemoryBarriers    = buffers_.data(),
                                .imageMemoryBarrierCount  = static_cast<uint32_t>(images_.size()),
                                .pImageMemoryBarriers     = images_.data()};
    vkCmdPipelineBarrier2(cmd, &info);
}

void FrameGraph::submitted(uint64_t submission, uint32_t slot, const DepthHistory& snapshot) {
    report_.previous_depth = snapshot.submission;
    prediction_            = snapshot;
    if (prediction_.buffer) prediction_.submission = submission;
    report_.frame_slot = slot;
    // Commit only once the queue accepts the frame. The two HDR images follow
    // submission order, independent of slot reuse, presentation and CPU waits.
    last_                    = current_;
    report_.submission       = submission;
    previousShading_         = currentShading_;
    report_.previous_history = key_.previous ? historySubmission_ : 0;
    if (key_.history) {
        history_[destination_].written = true;
        destination_ ^= 1;
        historySubmission_ = submission;
    } else
        historySubmission_ = 0;
    report_.render_width      = key_.width;
    report_.render_height     = key_.height;
    report_.jitter_x          = jitterX_;
    report_.jitter_y          = jitterY_;
    report_.previous_temporal = key_.temporalPrevious ? temporalSubmission_ : 0;
    if (key_.taa) {
        temporal_[temporalDest_].written = true;
        temporalDest_ ^= 1;
        temporalSubmission_ = submission;
    } else
        temporalSubmission_ = 0;

    report_.pooled_bytes = report_.pooled_images = 0;
    for (const auto& pool : pools_) {
        report_.pooled_bytes += pool.bytes();
        report_.pooled_images += pool.count();
    }
    report_.history_bytes = report_.history_images = 0;
    std::array<const Image*, 6 + maxFramesInFlight * 2> allocated{};
    auto account = [&](const Image* image) {
        if (!image || std::ranges::find(allocated, image) != allocated.end()) return;
        allocated[report_.history_images++] = image;
        report_.history_bytes += image->size;
    };
    for (const auto& h : history_)
        account(h.image.get());
    for (const auto& refs : retained_)
        for (const auto& h : refs)
            account(h.get());
    for (const auto& h : temporal_) {
        account(h.color.get());
        account(h.metadata.get());
    }
    report_.peak_bytes = std::max(report_.peak_bytes, report_.pooled_bytes + report_.history_bytes);
    report_.allocation_bytes.resize(last_->plan.resources.size());
    report_.active_transient_bytes = activeBytes_;
    for (size_t i = 0; i < last_->plan.resources.size(); ++i)
        report_.allocation_bytes[i] = bindings_[i].bytes;
}

Inspection FrameGraph::inspect() const {
    auto result = report_;
    if (last_) result.plan = last_->plan;
    return result;
}
}  // namespace gpu
