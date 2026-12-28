#include "vulkan/pipelines.h"

#include <array>

#include "assets/mesh.h"
#include "vulkan/check.h"
#include "vulkan/shader.h"

namespace gpu {
VkResult Pipelines::init(VkDevice device, VkFormat swapchainFormat, bool scene,
                         const Resources& resources, const Instancing& instances,
                         engine::profile::RendererStats& stats) {
    Shader vertShader{device};
    VK_TRY(vertShader.load(scene ? "scene.vert.spv" : "triangle.vert.spv"));

    std::array stages = {
        VkPipelineShaderStageCreateInfo{
            .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage  = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertShader.module,
            .pName  = "main",
        },
        VkPipelineShaderStageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .pName = "main",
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
        .vertexBindingDescriptionCount = scene ? 1u : 0u,
        .pVertexBindingDescriptions    = &binding,
        .vertexAttributeDescriptionCount = scene ? 6u : 0u,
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
        .attachmentCount = 1,
        .pAttachments    = &blendAttachment,
    };

    const std::array dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamicState{
        .sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()),
        .pDynamicStates    = dynamicStates.data(),
    };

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

    // Dynamic rendering: instead of a render pass, tell the pipeline the attachment formats
    VkPipelineRenderingCreateInfo renderingInfo{
        .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount    = 1,
        .pColorAttachmentFormats = scene ? &gpu::hdrFormat : &swapchainFormat,
        .depthAttachmentFormat   = scene ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED,
    };

    VkGraphicsPipelineCreateInfo createInfo{
        .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext               = &renderingInfo,
        .stageCount          = static_cast<uint32_t>(stages.size()),
        .pStages             = stages.data(),
        .pVertexInputState   = &vertexInput,
        .pInputAssemblyState = &inputAssembly,
        .pViewportState      = &viewportState,
        .pRasterizationState = &rasterizer,
        .pMultisampleState   = &multisampling,
        .pDepthStencilState  = scene ? &depth : nullptr,
        .pColorBlendState    = &colorBlending,
        .pDynamicState       = &dynamicState,
        .layout              = layout,
    };
    // App fragment programs share the mesh inputs, push constants and frame
    // descriptors. Build all variants here, outside command recording.
    auto buildVariants = [&](bool resolve, const char* builtin) -> VkResult {
        for (auto& effect : effects) {
            Shader fragment{device};
            if (&effect == &effects.front()) {
                VK_TRY(fragment.load(builtin));
            } else {
                const auto& path = resolve ? effect.program.resolve : effect.program.surface;
                if (path.empty()) continue;
                VK_TRY(fragment.loadFile(path));
            }
            stages[1].module = fragment.module;
            auto& target     = resolve ? effect.resolve : effect.surface;
            VK_TRY(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &createInfo, nullptr,
                                             &target));
            ++stats.pipelines_created;
        }
        return VK_SUCCESS;
    };
    VK_TRY(buildVariants(false, scene ? "scene.frag.spv" : "triangle.frag.spv"));
    if (!scene) {
        format = swapchainFormat;
        return VK_SUCCESS;
    }

    // All three passes share the frame descriptor and push-constant layout.
    Shader shadowShader{device}, quad{device};
    VK_TRY(shadowShader.load("shadow.vert.spv"));
    stages[0].module                            = shadowShader.module;
    vertexInput.vertexAttributeDescriptionCount = 3;  // Position, joint indices and weights.
    createInfo.stageCount                       = 1;
    colorBlending.attachmentCount = renderingInfo.colorAttachmentCount = 0;
    VK_TRY(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &createInfo, nullptr, &shadow));
    ++stats.pipelines_created;

    VK_TRY(quad.load("fullscreen.vert.spv"));
    stages[0].module                          = quad.module;
    createInfo.stageCount                     = 2;
    vertexInput.vertexBindingDescriptionCount = vertexInput.vertexAttributeDescriptionCount = 0;
    colorBlending.attachmentCount = renderingInfo.colorAttachmentCount = 1;
    renderingInfo.pColorAttachmentFormats                              = &swapchainFormat;
    renderingInfo.depthAttachmentFormat                                = VK_FORMAT_UNDEFINED;
    createInfo.pDepthStencilState                                      = nullptr;
    VK_TRY(buildVariants(true, "tone.frag.spv"));
    format = swapchainFormat;
    return VK_SUCCESS;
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
