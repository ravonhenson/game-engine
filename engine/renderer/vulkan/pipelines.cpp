#include "vulkan/pipelines.h"

#include <array>
#include <utility>

#include "assets/mesh.h"
#include "vulkan/check.h"
#include "vulkan/shader.h"

namespace gpu {
namespace {
enum class Pass {
    triangle,
    surface,
    prepassed,
    blend,
    shadow,
    maskedShadow,
    depth,
    resolve,
    motion,
    motionDepth,
    motionBlend,
    motionSky,
    temporal
};

VkResult build(VkDevice device, VkPipelineLayout layout, VkFormat swapchainFormat, Pass pass,
               VkShaderModule vertex, VkShaderModule fragment, VkPipeline& target) {
    const bool depthOnly =
        pass == Pass::shadow || pass == Pass::maskedShadow || pass == Pass::depth;
    const bool blend = pass == Pass::blend;
    const bool equal = pass == Pass::prepassed;
    const bool vectors =
        pass == Pass::motion || pass == Pass::motionDepth || pass == Pass::motionBlend;
    const bool sky        = pass == Pass::motionSky;
    const bool confidence = pass == Pass::motionBlend;
    const bool pair =
        pass == Pass::motion || pass == Pass::motionDepth || sky || pass == Pass::temporal;
    const bool mesh      = pass == Pass::surface || equal || blend || depthOnly || vectors;
    const bool testEqual = equal || sky || pass == Pass::motion;
    std::array stages    = {
        VkPipelineShaderStageCreateInfo{
               .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
               .stage  = VK_SHADER_STAGE_VERTEX_BIT,
               .module = vertex,
               .pName  = "main",
        },
        VkPipelineShaderStageCreateInfo{
               .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
               .stage  = VK_SHADER_STAGE_FRAGMENT_BIT,
               .module = fragment,
               .pName  = "main",
        },
    };

    const VkVertexInputBindingDescription binding{0, sizeof(assets::Vertex),
                                                  VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attributes[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Vertex, position)},
        {4, 0, VK_FORMAT_R16G16B16A16_UINT, offsetof(assets::Vertex, joints)},
        {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(assets::Vertex, weights)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(assets::Vertex, uv)},
        {6, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(assets::Vertex, color)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Vertex, normal)},
        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(assets::Vertex, tangent)}};
    const VkPipelineDepthStencilStateCreateInfo depth{
        .sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable  = VK_TRUE,
        .depthWriteEnable = (blend || testEqual || confidence) ? VK_FALSE : VK_TRUE,
        .depthCompareOp   = testEqual ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_LESS};
    VkPipelineVertexInputStateCreateInfo vertexInput{
        .sType                         = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = mesh ? 1u : 0u,
        .pVertexBindingDescriptions    = &binding,
        .vertexAttributeDescriptionCount = depthOnly || vectors ? (pass == Pass::shadow ? 3u : 5u)
                                           : mesh               ? 7u
                                                                : 0u,
        .pVertexAttributeDescriptions    = attributes,
    };

    const VkPipelineInputAssemblyStateCreateInfo inputAssembly{
        .sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,  // every 3 vertices = 1 triangle
    };

    const VkPipelineViewportStateCreateInfo viewportState{
        .sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount  = 1,
    };

    const VkPipelineRasterizationStateCreateInfo rasterizer{
        .sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode    = VK_CULL_MODE_NONE,
        .frontFace   = VK_FRONT_FACE_CLOCKWISE,
        .lineWidth   = 1.0f,
    };

    const VkPipelineMultisampleStateCreateInfo multisampling{
        .sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,  // no MSAA
    };

    // Accumulate coverage as well as radiance. Tone mapping adds uncovered sky.
    // Strict LESS keeps the first opaque fragment when two surfaces quantize
    // to the same depth. EQUAL admits both. Write only to uncovered pixels
    // to preserve the same winner, including coplanar triangles in one draw.
    const VkPipelineColorBlendAttachmentState blendAttachment{
        .blendEnable = blend || equal || confidence ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor =
            equal ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = equal ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp        = confidence ? VK_BLEND_OP_MIN : VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = equal ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = equal ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp        = VK_BLEND_OP_ADD,
        .colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    // Both MRTs disable blending, including the integer correspondence target.
    // Identical state keeps independentBlend optional.
    const VkPipelineColorBlendAttachmentState attachments[] = {blendAttachment, blendAttachment};
    const VkFormat formats[]                                = {gpu::hdrFormat, gpu::metadataFormat};
    const uint32_t count                                    = depthOnly ? 0u : pair ? 2u : 1u;
    VkPipelineColorBlendStateCreateInfo colorBlending{
        .sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = count,
        .pAttachments    = attachments,
    };

    const std::array dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamicState{
        .sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = std::size(dynamicStates),
        .pDynamicStates    = dynamicStates.data(),
    };

    // Dynamic rendering: instead of a render pass, tell the pipeline the attachment formats
    VkPipelineRenderingCreateInfo renderingInfo{
        .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount    = count,
        .pColorAttachmentFormats = confidence     ? &confidenceFormat
                                   : mesh || pair ? formats
                                                  : &swapchainFormat,
        .depthAttachmentFormat   = mesh || sky ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED,
    };

    VkGraphicsPipelineCreateInfo createInfo{
        .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext               = &renderingInfo,
        .stageCount          = fragment ? 2u : 1u,
        .pStages             = stages.data(),
        .pVertexInputState   = &vertexInput,
        .pInputAssemblyState = &inputAssembly,
        .pViewportState      = &viewportState,
        .pRasterizationState = &rasterizer,
        .pMultisampleState   = &multisampling,
        .pDepthStencilState  = mesh || sky ? &depth : nullptr,
        .pColorBlendState    = &colorBlending,
        .pDynamicState       = &dynamicState,
        .layout              = layout,
    };
    return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &createInfo, nullptr, &target);
}
}  // namespace

VkResult Pipelines::init(VkDevice device, VkFormat swapchainFormat, bool scene,
                         const Resources& resources, const Instancing::Pipeline& instances,
                         engine::profile::RendererStats& stats) {
    const VkPushConstantRange object{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(gpu::Object)};
    const VkDescriptorSetLayout layouts[] = {resources.frameLayout, resources.layout,
                                             instances.layout, resources.indexedLayout};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount         = scene ? (resources.indexedLayout ? 4u : 3u) : 0u,
        .pSetLayouts            = layouts,
        .pushConstantRangeCount = scene ? 1u : 0u,
        .pPushConstantRanges    = &object,
    };
    VK_TRY(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout));

    auto buildVariants = [&](Pass pass, const char* vert, const char* builtin) -> VkResult {
        Shader vertex{device};
        VK_TRY(vertex.load(vert));
        const bool resolve = pass == Pass::resolve;
        if (pass == Pass::prepassed) {
            Shader fragment{device};
            VK_TRY(fragment.load(builtin));
            VK_TRY(build(device, layout, swapchainFormat, pass, vertex.module, fragment.module,
                         prepassed));
            ++stats.pipelines_created;
            return VK_SUCCESS;
        }
        for (auto& effect : effects) {
            const auto& path = resolve ? effect.program.resolve : effect.program.surface;
            if (path.empty() && &effect != &effects.front()) continue;
            Shader fragment{device};
            VK_TRY(path.empty() ? fragment.load(builtin) : fragment.loadFile(path));
            auto& target = resolve ? effect.resolve : effect.surface;
            VK_TRY(build(device, layout, swapchainFormat, pass, vertex.module, fragment.module,
                         target));
            ++stats.pipelines_created;
            if (pass == Pass::surface) {
                VK_TRY(build(device, layout, swapchainFormat, Pass::blend, vertex.module,
                             fragment.module, effect.blended));
                ++stats.pipelines_created;
            }
        }
        return VK_SUCCESS;
    };
    if (scene) {
        if (resources.indexedLayout) {
            auto variant = [&](Pass pass, const char* vert, const char* frag,
                               VkPipeline& out) -> VkResult {
                Shader v{device}, f{device};
                VK_TRY(v.load(vert));
                VK_TRY(f.load(frag));
                VK_TRY(build(device, layout, swapchainFormat, pass, v.module, f.module, out));
                ++stats.pipelines_created;
                return VK_SUCCESS;
            };
            constexpr auto vs = "indexed_scene.vert.spv", fs = "indexed_scene.frag.spv";
            constexpr auto mask     = "indexed_shadow_mask.frag.spv";
            constexpr auto velocity = "indexed_motion.vert.spv",
                           vectors  = "indexed_motion.frag.spv";
            VK_TRY(variant(Pass::surface, vs, fs, indexed.surface));
            VK_TRY(variant(Pass::prepassed, vs, fs, indexed.prepassed));
            VK_TRY(variant(Pass::blend, vs, fs, indexed.blended));
            VK_TRY(variant(Pass::maskedShadow, "indexed_shadow_mask.vert.spv", mask,
                           indexed.maskedShadow));
            VK_TRY(variant(Pass::depth, "indexed_depth.vert.spv", mask, indexed.maskedDepth));
            VK_TRY(variant(Pass::motion, velocity, vectors, indexed.motion));
            VK_TRY(variant(Pass::motionDepth, velocity, vectors, indexed.motionDepth));
            VK_TRY(variant(Pass::motionBlend, velocity, "indexed_transparency.frag.spv",
                           indexed.motionBlend));
        }
        VK_TRY(buildVariants(Pass::prepassed, "scene.vert.spv", "scene.frag.spv"));
        VK_TRY(buildVariants(Pass::surface, "scene.vert.spv", "scene.frag.spv"));
        Shader vertex{device};
        VK_TRY(vertex.load("shadow.vert.spv"));
        VK_TRY(build(device, layout, swapchainFormat, Pass::shadow, vertex.module, {}, shadow));
        ++stats.pipelines_created;
        Shader maskVertex{device}, maskFragment{device};
        VK_TRY(maskVertex.load("shadow_mask.vert.spv"));
        VK_TRY(maskFragment.load("shadow_mask.frag.spv"));
        VK_TRY(build(device, layout, swapchainFormat, Pass::maskedShadow, maskVertex.module,
                     maskFragment.module, maskedShadow));
        ++stats.pipelines_created;
        Shader depthVertex{device};
        VK_TRY(depthVertex.load("depth.vert.spv"));
        VK_TRY(build(device, layout, swapchainFormat, Pass::depth, depthVertex.module, {}, depth));
        VK_TRY(build(device, layout, swapchainFormat, Pass::depth, depthVertex.module,
                     maskFragment.module, maskedDepth));
        stats.pipelines_created += 2;
        VK_TRY(buildVariants(Pass::resolve, "fullscreen.vert.spv", "tone.frag.spv"));
        Shader fullscreen{device}, edges{device};
        VK_TRY(fullscreen.load("fullscreen.vert.spv"));
        VK_TRY(edges.load("antialias.frag.spv"));
        VK_TRY(build(device, layout, swapchainFormat, Pass::resolve, fullscreen.module,
                     edges.module, antialias));
        ++stats.pipelines_created;
        Shader motionVertex{device}, motionFragment{device};
        VK_TRY(motionVertex.load("motion.vert.spv"));
        VK_TRY(motionFragment.load("motion.frag.spv"));
        VK_TRY(build(device, layout, swapchainFormat, Pass::motion, motionVertex.module,
                     motionFragment.module, motion));
        VK_TRY(build(device, layout, swapchainFormat, Pass::motionDepth, motionVertex.module,
                     motionFragment.module, motionDepth));
        ++stats.pipelines_created;
        Shader confidence{device};
        VK_TRY(confidence.load("transparency.frag.spv"));
        VK_TRY(build(device, layout, swapchainFormat, Pass::motionBlend, motionVertex.module,
                     confidence.module, motionBlend));
        stats.pipelines_created += 2;
        auto screen = [&](Pass pass, const char* file, VkPipeline& out) -> VkResult {
            Shader fragment{device};
            VK_TRY(fragment.load(file));
            VK_TRY(build(device, layout, swapchainFormat, pass, fullscreen.module, fragment.module,
                         out));
            ++stats.pipelines_created;
            return VK_SUCCESS;
        };
        VK_TRY(screen(Pass::motionSky, "motion_sky.frag.spv", motionSky));
        VK_TRY(screen(Pass::temporal, "temporal.frag.spv", temporal));
        VK_TRY(screen(Pass::resolve, "temporal_present.frag.spv", temporalPresent));
    } else {
        VK_TRY(buildVariants(Pass::triangle, "triangle.vert.spv", "triangle.frag.spv"));
    }
    format = swapchainFormat;
    return VK_SUCCESS;
}

VkResult Pipelines::reloadSurface(VkDevice device, std::string path) {
    Shader vertex{device}, fragment{device};
    VK_TRY(vertex.load("scene.vert.spv"));
    VK_TRY(path.empty() ? fragment.load("scene.frag.spv") : fragment.loadFile(path));
    VkPipeline candidate{}, blended{};
    VK_TRY(build(device, layout, format, Pass::surface, vertex.module, fragment.module, candidate));
    auto result =
        build(device, layout, format, Pass::blend, vertex.module, fragment.module, blended);
    // Replace the pair atomically, after all submitted draws have completed.
    if (result == VK_SUCCESS) result = vkDeviceWaitIdle(device);
    if (result == VK_SUCCESS) {
        auto& active           = effects.front();
        active.program.surface = std::move(path);
        std::swap(active.surface, candidate);
        std::swap(active.blended, blended);
    }
    vkDestroyPipeline(device, candidate, nullptr);
    vkDestroyPipeline(device, blended, nullptr);
    return result;
}

void Pipelines::clear(VkDevice device) {
    format = VK_FORMAT_UNDEFINED;
    for (auto p : {indexed.surface, indexed.prepassed, indexed.blended, indexed.maskedShadow,
                   indexed.maskedDepth, indexed.motion, indexed.motionDepth, indexed.motionBlend})
        vkDestroyPipeline(device, p, nullptr);
    indexed = {};
    for (auto* p : {&motion, &motionDepth, &motionBlend, &motionSky, &temporal, &temporalPresent}) {
        vkDestroyPipeline(device, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    vkDestroyPipeline(device, depth, nullptr);
    vkDestroyPipeline(device, maskedDepth, nullptr);
    vkDestroyPipeline(device, prepassed, nullptr);
    depth = maskedDepth = prepassed = VK_NULL_HANDLE;
    vkDestroyPipeline(device, shadow, nullptr);
    vkDestroyPipeline(device, maskedShadow, nullptr);
    vkDestroyPipeline(device, antialias, nullptr);
    maskedShadow = shadow = antialias = VK_NULL_HANDLE;
    for (auto& effect : effects) {
        vkDestroyPipeline(device, effect.surface, nullptr);
        vkDestroyPipeline(device, effect.blended, nullptr);
        vkDestroyPipeline(device, effect.resolve, nullptr);
        effect.blended = effect.surface = effect.resolve = VK_NULL_HANDLE;
    }
    vkDestroyPipelineLayout(device, layout, nullptr);
    layout = {};
}

}  // namespace gpu
