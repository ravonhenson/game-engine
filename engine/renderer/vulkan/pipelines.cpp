#include "vulkan/pipelines.h"

#include <array>
#include <utility>

#include "assets/mesh.h"
#include "vulkan/check.h"
#include "vulkan/shader.h"

namespace gpu {
namespace {
enum class Pass { triangle, surface, shadow, resolve };

VkResult build(VkDevice device, VkPipelineLayout layout, VkFormat swapchainFormat, Pass pass,
               VkShaderModule vertex, VkShaderModule fragment, VkPipeline& target) {
    const bool mesh   = pass == Pass::surface || pass == Pass::shadow;
    const bool shadow = pass == Pass::shadow;
    std::array stages = {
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
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Vertex, normal)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(assets::Vertex, uv)},
        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(assets::Vertex, tangent)}};
    const VkPipelineDepthStencilStateCreateInfo depth{
        .sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable  = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp   = VK_COMPARE_OP_LESS};
    VkPipelineVertexInputStateCreateInfo vertexInput{
        .sType                         = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = mesh ? 1u : 0u,
        .pVertexBindingDescriptions    = &binding,
        .vertexAttributeDescriptionCount = shadow ? 3u
                                           : mesh ? 6u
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

    // Blending off: fragment color overwrites the pixel
    const VkPipelineColorBlendAttachmentState blendAttachment{
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo colorBlending{
        .sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = shadow ? 0u : 1u,
        .pAttachments    = &blendAttachment,
    };

    const std::array dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamicState{
        .sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()),
        .pDynamicStates    = dynamicStates.data(),
    };

    // Dynamic rendering: instead of a render pass, tell the pipeline the attachment formats
    VkPipelineRenderingCreateInfo renderingInfo{
        .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount    = shadow ? 0u : 1u,
        .pColorAttachmentFormats = mesh ? &gpu::hdrFormat : &swapchainFormat,
        .depthAttachmentFormat   = mesh ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED,
    };

    VkGraphicsPipelineCreateInfo createInfo{
        .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext               = &renderingInfo,
        .stageCount          = shadow ? 1u : 2u,
        .pStages             = stages.data(),
        .pVertexInputState   = &vertexInput,
        .pInputAssemblyState = &inputAssembly,
        .pViewportState      = &viewportState,
        .pRasterizationState = &rasterizer,
        .pMultisampleState   = &multisampling,
        .pDepthStencilState  = mesh ? &depth : nullptr,
        .pColorBlendState    = &colorBlending,
        .pDynamicState       = &dynamicState,
        .layout              = layout,
    };
    return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &createInfo, nullptr, &target);
}
}  // namespace

VkResult Pipelines::init(VkDevice device, VkFormat swapchainFormat, bool scene,
                         const Resources& resources, const Instancing& instances,
                         engine::profile::RendererStats& stats) {
    const VkPushConstantRange object{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(gpu::Object)};
    const VkDescriptorSetLayout layouts[] = {resources.frameLayout, resources.layout,
                                             instances.layout};
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount         = scene ? 3u : 0u,
        .pSetLayouts            = layouts,
        .pushConstantRangeCount = scene ? 1u : 0u,
        .pPushConstantRanges    = &object,
    };
    VK_TRY(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout));

    auto buildVariants = [&](Pass pass, const char* vert, const char* builtin) -> VkResult {
        Shader vertex{device};
        VK_TRY(vertex.load(vert));
        const bool resolve = pass == Pass::resolve;
        for (auto& effect : effects) {
            const auto& path = resolve ? effect.program.resolve : effect.program.surface;
            if (path.empty() && &effect != &effects.front()) continue;
            Shader fragment{device};
            VK_TRY(path.empty() ? fragment.load(builtin) : fragment.loadFile(path));
            auto& target = resolve ? effect.resolve : effect.surface;
            VK_TRY(build(device, layout, swapchainFormat, pass, vertex.module, fragment.module,
                         target));
            ++stats.pipelines_created;
        }
        return VK_SUCCESS;
    };
    if (scene) {
        VK_TRY(buildVariants(Pass::surface, "scene.vert.spv", "scene.frag.spv"));
        Shader vertex{device};
        VK_TRY(vertex.load("shadow.vert.spv"));
        VK_TRY(build(device, layout, swapchainFormat, Pass::shadow, vertex.module, {}, shadow));
        ++stats.pipelines_created;
        VK_TRY(buildVariants(Pass::resolve, "fullscreen.vert.spv", "tone.frag.spv"));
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
    VkPipeline candidate{};
    VK_TRY(build(device, layout, format, Pass::surface, vertex.module, fragment.module, candidate));
    // Submitted frames can still reference the old pipeline. Also retain the
    // successful path for rebuilds when the swapchain format changes.
    const auto result = vkDeviceWaitIdle(device);
    if (result == VK_SUCCESS) {
        auto& active           = effects.front();
        active.program.surface = std::move(path);
        std::swap(active.surface, candidate);
    }
    vkDestroyPipeline(device, candidate, nullptr);
    return result;
}

void Pipelines::clear(VkDevice device) {
    format = VK_FORMAT_UNDEFINED;
    vkDestroyPipeline(device, shadow, nullptr);
    shadow = VK_NULL_HANDLE;
    for (auto& effect : effects) {
        vkDestroyPipeline(device, effect.surface, nullptr);
        vkDestroyPipeline(device, effect.resolve, nullptr);
        effect.surface = effect.resolve = VK_NULL_HANDLE;
    }
    vkDestroyPipelineLayout(device, layout, nullptr);
    layout = {};
}

}  // namespace gpu
