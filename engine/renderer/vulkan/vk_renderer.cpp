#include "vulkan/vk_renderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "vulkan/asset_cache.h"
#include "vulkan/instancing.h"
#include "vulkan/resources.h"

namespace {

constexpr std::string_view kShaderDir         = SHADER_DIR;  // set by CMake
constexpr std::string_view kPortabilitySubset = "VK_KHR_portability_subset";

#define VK_TRY(call)                             \
    do {                                         \
        const VkResult status = (call);          \
        if (status != VK_SUCCESS) return status; \
    } while (false)

template <class T, class Fn, class... Args>
VkResult enumerate(std::vector<T>& items, Fn fn, Args... args) {
    uint32_t count = 0;
    VK_TRY(fn(args..., &count, nullptr));
    items.resize(count);
    if (!count) return VK_SUCCESS;
    VK_TRY(fn(args..., &count, items.data()));
    items.resize(count);
    return VK_SUCCESS;
}

struct Shader {
    VkDevice device;
    VkShaderModule module = VK_NULL_HANDLE;
    ~Shader() { vkDestroyShaderModule(device, module, nullptr); }

    VkResult load(std::string_view filename) {
        return loadFile(std::format("{}/{}", kShaderDir, filename));
    }

    VkResult loadFile(const std::string& path) {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = file.tellg();
        if (size < 20 || size % sizeof(uint32_t)) {
            std::cerr << "Missing or invalid shader " << path << '\n';
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        std::vector<uint32_t> words(size / sizeof(uint32_t));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(words.data()), size) ||
            words.front() != 0x07230203) {
            std::cerr << "Invalid SPIR-V shader " << path << '\n';
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        const VkShaderModuleCreateInfo info{
            .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = static_cast<size_t>(size),
            .pCode    = words.data(),
        };
        return vkCreateShaderModule(device, &info, nullptr, &module);
    }
};
// Called by the validation layer whenever we misuse the API.
VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void*) {
    const auto level =
        severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "error" : "warning";
    std::cerr << std::format("[vulkan {}] {}\n", level, data->pMessage);
    return VK_FALSE;  // VK_TRUE would make the offending call fail
}

// Records a layout transition: "finish these earlier writes, then move the image to a new layout
// before these later stages touch it." Images must be in the right layout for each use.
void transitionImage(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                     VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                     VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess,
                     VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
    const VkImageMemoryBarrier2 barrier{
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask        = srcStage,
        .srcAccessMask       = srcAccess,
        .dstStageMask        = dstStage,
        .dstAccessMask       = dstAccess,
        .oldLayout           = from,
        .newLayout           = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image,
        .subresourceRange    = {aspect, 0, 1, 0, 1},
    };
    const VkDependencyInfo dependency{
        .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers    = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

}  // namespace

struct VulkanState {
    bool scene = false;
    gpu::Resources resources;
    gpu::Instancing instances;
    gpu::AssetCache assets{resources};

    platform::Window* window = nullptr;

    VkInstance instance                = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface               = VK_NULL_HANDLE;

    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    uint32_t queueFamily            = 0;
    VkDevice device                 = VK_NULL_HANDLE;
    VkQueue queue                   = VK_NULL_HANDLE;

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchainFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D swapchainExtent{};
    std::vector<VkImage> swapchainImages;
    std::vector<VkImageView> swapchainImageViews;

    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    struct Effect {
        engine::EffectProgram program;
        VkPipeline surface{}, resolve{};
    };
    // Only slot zero owns the defaults. Other slots can inherit either pipeline.
    std::vector<Effect> effects{1};
    VkPipeline shadowPipeline{};
    engine::Lighting lighting;
    bool canCapture = false;

    VkCommandPool commandPool     = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;

    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    std::vector<VkSemaphore> renderFinished;  // one per swapchain image
    VkFence inFlight = VK_NULL_HANDLE;
    VkQueryPool timestamps{};
    bool profiling         = false;
    bool pendingTimestamps = false;
    engine::profile::RendererStats stats;

    VkResult enableProfiling() {
        if (profiling) return VK_SUCCESS;
        if (stats.submitted) return VK_ERROR_INITIALIZATION_FAILED;
        if (stats.timestamp_bits) {
            const VkQueryPoolCreateInfo info{.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                             .queryType  = VK_QUERY_TYPE_TIMESTAMP,
                                             .queryCount = 2};
            VK_TRY(vkCreateQueryPool(device, &info, nullptr, &timestamps));
        }
        profiling = true;
        return VK_SUCCESS;
    }

    VkResult collectTimestamps() {
        if (!pendingTimestamps) return VK_SUCCESS;
        uint64_t ticks[2]{};
        VK_TRY(vkGetQueryPoolResults(device, timestamps, 0, 2, sizeof(ticks), ticks,
                                     sizeof(uint64_t), VK_QUERY_RESULT_64_BIT));
        stats.frame.previous_gpu_ms = engine::profile::timestamp_ms(
            ticks[0], ticks[1], stats.timestamp_bits, stats.timestamp_period_ns);
        pendingTimestamps = false;
        return VK_SUCCESS;
    }

    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger = nullptr;

    VkResult init() {
        VK_TRY(createInstance());
        surface = platform::create_surface(window, instance);
        if (!surface) return VK_ERROR_SURFACE_LOST_KHR;
        VK_TRY(pickPhysicalDevice());
        VK_TRY(createLogicalDevice());
        VK_TRY(createCommandBuffer());
        if (scene) {
            resources.physical = physicalDevice;
            resources.device   = device;
            resources.queue    = queue;
            resources.cmd      = commandBuffer;
            VK_TRY(resources.init());
            Shader cull{device};
            VK_TRY(cull.load("cull.comp.spv"));
            VK_TRY(instances.init(resources, cull.module));
            ++stats.pipelines_created;
        }
        VK_TRY(createSwapchain());
        VK_TRY(createGraphicsPipeline());
        return createSyncObjects();
    }

    VkResult createInstance() {
        // Creating a Vulkan instance is the first step in using Vulkan.
        // It represents the connection between the application and the Vulkan library.
        const VkApplicationInfo appInfo{
            .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
            .pApplicationName   = "Game Engine",
            .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
            .pEngineName        = "Game Engine",
            .engineVersion      = VK_MAKE_VERSION(1, 0, 0),
            .apiVersion         = VK_API_VERSION_1_3,
        };

        const auto platformExtensions = platform::required_instance_extensions();
        std::vector<const char*> extensions(platformExtensions.begin(), platformExtensions.end());

        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);

        const std::array layers = {"VK_LAYER_KHRONOS_validation"};

        const VkDebugUtilsMessengerCreateInfoEXT debugInfo{
            .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,

            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,

            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,

            .pfnUserCallback = debugCallback,
        };

        const VkInstanceCreateInfo createInfo{
            // Structure type for instance creation info.
            .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,

            // Pointer to the debug messenger creation info, allowing Vulkan to set up the debug
            // callback.
            .pNext = &debugInfo,

            // Allows Vulkan to enumerate portability devices like MoltenVK on macOS.
            .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,

            // Passing memory address of existing application information struct.
            .pApplicationInfo = &appInfo,

            // Explicitly converting size of layers array to uint32_t for Vulkan API compatibility.
            .enabledLayerCount = static_cast<uint32_t>(layers.size()),

            // Vulkan is a C API. We provide pointers to their underlying data,
            // as it doesn't know about C++ containers like std::array or std::vector.
            .ppEnabledLayerNames     = layers.data(),
            .enabledExtensionCount   = static_cast<uint32_t>(extensions.size()),
            .ppEnabledExtensionNames = extensions.data(),
        };

        VK_TRY(vkCreateInstance(&createInfo, nullptr, &instance));
        const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (!createMessenger || !destroyMessenger) return VK_ERROR_EXTENSION_NOT_PRESENT;
        return createMessenger(instance, &debugInfo, nullptr, &messenger);
    }
    // Physical device + queue family
    // A physical device is a GPU + driver. The SDK installs two drivers for the same M5
    // (MoltenVK and KosmicKrisp), so pick MoltenVK explicitly.
    // GPUs expose queues grouped into families by capability; we need one that can both
    // draw (graphics) and present to our surface.
    // -----------------------------------------------------------------------------------------
    VkResult pickPhysicalDevice() {
        std::vector<VkPhysicalDevice> candidates;
        VK_TRY(enumerate(candidates, vkEnumeratePhysicalDevices, instance));
        for (VkPhysicalDevice candidate : candidates) {
            VkPhysicalDeviceDriverProperties driver{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
            };
            VkPhysicalDeviceProperties2 properties{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                .pNext = &driver,  // pNext chains let one call fill several structs
            };
            vkGetPhysicalDeviceProperties2(candidate, &properties);

            if (driver.driverID == VK_DRIVER_ID_MOLTENVK) {
                physicalDevice            = candidate;
                stats.timestamp_period_ns = properties.properties.limits.timestampPeriod;
                std::cout << std::format("GPU: {} ({} {})\n", properties.properties.deviceName,
                                         driver.driverName, driver.driverInfo);
                break;
            }
        }
        if (physicalDevice == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;

        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, families.data());
        std::optional<uint32_t> found;
        for (uint32_t i = 0; i < families.size(); ++i) {
            VkBool32 canPresent = VK_FALSE;
            VK_TRY(vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, i, surface, &canPresent));
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && canPresent &&
                (!scene || (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT))) {
                found = i;
                break;
            }
        }
        if (!found) return VK_ERROR_INITIALIZATION_FAILED;
        queueFamily          = *found;
        stats.timestamp_bits = families[queueFamily].timestampValidBits;
        return VK_SUCCESS;
    }

    // Logical device + queue
    // Our session with the GPU. Device-level extensions and features are switched on here, and
    // the queues we asked for come into existence.
    // -----------------------------------------------------------------------------------------
    VkResult createLogicalDevice() {
        std::vector<const char*> extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};

        // MoltenVK isn't 100% conformant (Metal lacks a few features). It advertises this
        // extension to say so, and the spec requires us to enable it when present.

        std::vector<VkExtensionProperties> available;
        VK_TRY(enumerate(available, vkEnumerateDeviceExtensionProperties, physicalDevice, nullptr));
        if (std::ranges::any_of(available, [](const VkExtensionProperties& e) {
                return e.extensionName == kPortabilitySubset;
            })) {
            extensions.push_back(kPortabilitySubset.data());
        }

        VkPhysicalDeviceVulkan13Features features13{
            .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
            .synchronization2 = VK_TRUE,  // simpler barriers and submits
            .dynamicRendering = VK_TRUE,  // no VkRenderPass / VkFramebuffer objects
        };

        const float priority = 1.0f;
        const VkDeviceQueueCreateInfo queueInfo{
            .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = queueFamily,
            .queueCount       = 1,
            .pQueuePriorities = &priority,
        };

        const VkDeviceCreateInfo createInfo{
            .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
            .pNext                   = &features13,
            .queueCreateInfoCount    = 1,
            .pQueueCreateInfos       = &queueInfo,
            .enabledExtensionCount   = static_cast<uint32_t>(extensions.size()),
            .ppEnabledExtensionNames = extensions.data(),
        };
        VK_TRY(vkCreateDevice(physicalDevice, &createInfo, nullptr, &device));
        vkGetDeviceQueue(device, queueFamily, 0, &queue);
        return VK_SUCCESS;
    }

    // Swapchain + image views
    // A ring of images owned by the window system. Each frame: borrow one, draw into it, hand
    // it back to be shown. Image views describe how to interpret an image (format, which
    // mip levels/layers) and are what rendering actually binds to.
    // -----------------------------------------------------------------------------------------
    VkResult createSwapchain() {
        int w, h;
        platform::framebuffer_size(window, w, h);
        VkSurfaceCapabilitiesKHR capabilities;
        VK_TRY(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &capabilities));

        // 8-bit BGRA with sRGB encoding: the GPU converts our linear colors on write

        std::vector<VkSurfaceFormatKHR> formats;
        VK_TRY(enumerate(formats, vkGetPhysicalDeviceSurfaceFormatsKHR, physicalDevice, surface));
        if (formats.empty()) return VK_ERROR_FORMAT_NOT_SUPPORTED;
        const auto preferred = std::ranges::find_if(formats, [](const VkSurfaceFormatKHR& f) {
            return f.format == VK_FORMAT_B8G8R8A8_SRGB &&
                   f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        });
        const VkSurfaceFormatKHR surfaceFormat =
            preferred != formats.end() ? *preferred : formats.front();

        // The surface usually dictates the size; the max-value sentinel means "you choose"
        swapchainExtent = capabilities.currentExtent;
        if (swapchainExtent.width == std::numeric_limits<uint32_t>::max()) {
            int width = 0, height = 0;
            platform::framebuffer_size(window, width, height);
            swapchainExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
        }

        // One more than the minimum so we're not stuck waiting on the presentation engine
        uint32_t imageCount = capabilities.minImageCount + 1;
        if (capabilities.maxImageCount > 0) {
            imageCount = std::min(imageCount, capabilities.maxImageCount);
        }

        if (scene && preferred == formats.end()) return VK_ERROR_FORMAT_NOT_SUPPORTED;
        canCapture = scene && (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                        (canCapture ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        const VkSwapchainCreateInfoKHR createInfo{
            .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
            .surface          = surface,
            .minImageCount    = imageCount,
            .imageFormat      = surfaceFormat.format,
            .imageColorSpace  = surfaceFormat.colorSpace,
            .imageExtent      = swapchainExtent,
            .imageArrayLayers = 1,
            .imageUsage       = usage,
            .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,  // used by one queue family
            .preTransform     = capabilities.currentTransform,
            .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
            .presentMode = VK_PRESENT_MODE_FIFO_KHR,  // vsync; the only mode guaranteed to exist
            .clipped     = VK_TRUE,
        };
        VK_TRY(vkCreateSwapchainKHR(device, &createInfo, nullptr, &swapchain));
        swapchainFormat = surfaceFormat.format;
        if (scene) VK_TRY(resources.createTargets(swapchainExtent));

        VK_TRY(enumerate(swapchainImages, vkGetSwapchainImagesKHR, device, swapchain));

        swapchainImageViews.resize(swapchainImages.size());
        for (size_t i = 0; i < swapchainImages.size(); ++i) {
            const VkImageViewCreateInfo viewInfo{
                .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image            = swapchainImages[i],
                .viewType         = VK_IMAGE_VIEW_TYPE_2D,
                .format           = swapchainFormat,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            };
            VK_TRY(vkCreateImageView(device, &viewInfo, nullptr, &swapchainImageViews[i]));
        }
        return VK_SUCCESS;
    }

    // Graphics pipeline
    // All GPU state for a draw, baked into one immutable object: shaders plus every
    // fixed-function setting. Expensive to create, cheap to bind. Viewport and scissor are
    // left dynamic so they're set per frame instead of baked in.
    // -----------------------------------------------------------------------------------------
    VkResult createGraphicsPipeline() {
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
            {4, 0, VK_FORMAT_R32_UINT, offsetof(assets::Vertex, joint)},
            {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Vertex, normal)},
            {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(assets::Vertex, uv)},
            {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(assets::Vertex, tangent)}};
        const VkPipelineDepthStencilStateCreateInfo depth{
            .sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable  = VK_TRUE,
            .depthWriteEnable = VK_TRUE,
            .depthCompareOp   = VK_COMPARE_OP_LESS};
        VkPipelineVertexInputStateCreateInfo vertexInput{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount   = scene ? 1u : 0u,
            .pVertexBindingDescriptions      = &binding,
            .vertexAttributeDescriptionCount = scene ? 5u : 0u,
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
        VK_TRY(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout));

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
            .layout              = pipelineLayout,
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
        if (!scene) return VK_SUCCESS;

        // All three passes share the frame descriptor and push-constant layout.
        Shader shadow{device}, quad{device};
        VK_TRY(shadow.load("shadow.vert.spv"));
        stages[0].module                            = shadow.module;
        vertexInput.vertexAttributeDescriptionCount = 2;
        createInfo.stageCount                       = 1;
        colorBlending.attachmentCount = renderingInfo.colorAttachmentCount = 0;
        VK_TRY(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &createInfo, nullptr,
                                         &shadowPipeline));
        ++stats.pipelines_created;

        VK_TRY(quad.load("fullscreen.vert.spv"));
        stages[0].module                          = quad.module;
        createInfo.stageCount                     = 2;
        vertexInput.vertexBindingDescriptionCount = vertexInput.vertexAttributeDescriptionCount = 0;
        colorBlending.attachmentCount = renderingInfo.colorAttachmentCount = 1;
        renderingInfo.pColorAttachmentFormats                              = &swapchainFormat;
        renderingInfo.depthAttachmentFormat                                = VK_FORMAT_UNDEFINED;
        createInfo.pDepthStencilState                                      = nullptr;
        return buildVariants(true, "tone.frag.spv");
    }

    // Command buffer
    // GPU work isn't executed when you call vkCmd*; it's recorded into a command buffer, then
    // submitted to a queue in one go. Buffers are allocated from a pool tied to a queue family.
    // -----------------------------------------------------------------------------------------
    VkResult createCommandBuffer() {
        const VkCommandPoolCreateInfo poolInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,  // re-record every frame
            .queueFamilyIndex = queueFamily,
        };
        VK_TRY(vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool));

        const VkCommandBufferAllocateInfo allocInfo{
            .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool        = commandPool,
            .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        VK_TRY(vkAllocateCommandBuffers(device, &allocInfo, &commandBuffer));
        return VK_SUCCESS;
    }

    // Sync objects
    // The GPU runs asynchronously, so ordering has to be explicit:
    //   semaphore = GPU waits on GPU (acquire -> render -> present)
    //   fence     = CPU waits on GPU (don't re-record the command buffer while it's in use)
    // -----------------------------------------------------------------------------------------
    VkResult createSyncObjects() {
        const VkSemaphoreCreateInfo semaphoreInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_TRY(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &imageAvailable));

        // Presentation may still hold a semaphore after our fence signals, so each swapchain
        // image gets its own "render finished" semaphore
        renderFinished.resize(swapchainImages.size());
        for (VkSemaphore& semaphore : renderFinished) {
            VK_TRY(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore));
        }

        const VkFenceCreateInfo fenceInfo{
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .flags = VK_FENCE_CREATE_SIGNALED_BIT,  // so the first frame's wait returns at once
        };
        VK_TRY(vkCreateFence(device, &fenceInfo, nullptr, &inFlight));
        return VK_SUCCESS;
    }

    void releasePipelines() {
        vkDestroyPipeline(device, shadowPipeline, nullptr);
        shadowPipeline = VK_NULL_HANDLE;
        for (auto& effect : effects) {
            vkDestroyPipeline(device, effect.surface, nullptr);
            vkDestroyPipeline(device, effect.resolve, nullptr);
            effect.surface = effect.resolve = VK_NULL_HANDLE;
        }
        vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        pipelineLayout = {};
    }

    void releaseTargets() {
        vkDestroyFence(device, inFlight, nullptr);
        for (VkSemaphore semaphore : renderFinished)
            vkDestroySemaphore(device, semaphore, nullptr);
        vkDestroySemaphore(device, imageAvailable, nullptr);
        resources.hdr.reset();
        for (VkImageView view : swapchainImageViews)
            vkDestroyImageView(device, view, nullptr);
        vkDestroySwapchainKHR(device, swapchain,
                              nullptr);  // owns the images; don't destroy them

        resources.depth.reset();
        swapchainImageViews.clear();
        renderFinished.clear();
        swapchain      = {};
        inFlight       = {};
        imageAvailable = {};
    }

    VkResult rebuild() {
        VK_TRY(vkDeviceWaitIdle(device));
        const auto previousFormat = swapchainFormat;
        releaseTargets();
        VK_TRY(createSwapchain());
        // Viewport and scissor are dynamic. A size change alone keeps every pipeline valid.
        if (previousFormat != swapchainFormat) {
            releasePipelines();
            VK_TRY(createGraphicsPipeline());
        }
        return createSyncObjects();
    }

    VkResult drawFrame(const engine::Camera& camera = {}, std::span<const engine::Draw> draws = {},
                       engine::PointLight light = {}, const char* capture = nullptr,
                       const engine::InstanceScene& population = {}) {
        int width, height;
        platform::framebuffer_size(window, width, height);
        if (width <= 0 || height <= 0) {
            if (capture) return VK_ERROR_OUT_OF_DATE_KHR;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            return VK_SUCCESS;
        }
        if (width != int(swapchainExtent.width) || height != int(swapchainExtent.height))
            VK_TRY(rebuild());
        gpu::Buffer readback;
        if (capture) {
            if (!canCapture) return VK_ERROR_FEATURE_NOT_PRESENT;
            VK_TRY(resources.makeReadback(
                readback, VkDeviceSize(swapchainExtent.width) * swapchainExtent.height * 4));
        }
        stats.frame = {};
        // Wait until the GPU is done with the previous frame's command buffer
        {
            engine::profile::Scope timer(profiling, stats.frame.fence_ms);
            VK_TRY(vkWaitForFences(device, 1, &inFlight, VK_TRUE, UINT64_MAX));
        }
        VK_TRY(collectTimestamps());
        // Borrow an image; imageAvailable is signaled once it's actually free to draw into.

        uint32_t imageIndex = 0;
        VkResult acquired;
        {
            engine::profile::Scope timer(profiling, stats.frame.acquire_ms);
            acquired =
                vkAcquireNextImageKHR(device, swapchain, std::numeric_limits<uint64_t>::max(),
                                      imageAvailable, VK_NULL_HANDLE, &imageIndex);
        }
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) return capture ? acquired : rebuild();
        if (acquired != VK_SUBOPTIMAL_KHR) VK_TRY(acquired);

        if (scene) {
            const float aspect = float(swapchainExtent.width) / swapchainExtent.height;
            VK_TRY(resources.updateCamera(camera, aspect, light, lighting));
            engine::profile::Scope timer(profiling, stats.frame.instances_ms);
            if (profiling) VK_TRY(instances.collect(device, stats.frame));
            VK_TRY(instances.prepare(resources, population, camera, aspect, lighting.shadows,
                                     uint32_t(draws.size())));
        }
        {
            engine::profile::Scope timer(profiling, stats.frame.record_ms);
            VK_TRY(recordCommandBuffer(imageIndex, draws, readback.handle));
        }

        // Submit: wait for the image before writing color, signal when rendering is done,
        // and signal the fence so the CPU knows when this command buffer is free again
        const VkSemaphoreSubmitInfo waitInfo{
            .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = imageAvailable,
            .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        };
        const VkSemaphoreSubmitInfo signalInfo{
            .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = renderFinished[imageIndex],
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        };
        const VkCommandBufferSubmitInfo commandInfo{
            .sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .commandBuffer = commandBuffer,
        };
        const VkSubmitInfo2 submitInfo{
            .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .waitSemaphoreInfoCount   = 1,
            .pWaitSemaphoreInfos      = &waitInfo,
            .commandBufferInfoCount   = 1,
            .pCommandBufferInfos      = &commandInfo,
            .signalSemaphoreInfoCount = 1,
            .pSignalSemaphoreInfos    = &signalInfo,
        };
        VK_TRY(vkResetFences(device, 1, &inFlight));
        {
            engine::profile::Scope timer(profiling, stats.frame.submit_ms);
            VK_TRY(vkQueueSubmit2(queue, 1, &submitInfo, inFlight));
        }
        ++stats.submitted;
        pendingTimestamps = timestamps != VK_NULL_HANDLE;

        // Hand the image back to be shown once rendering has finished
        const VkPresentInfoKHR presentInfo{
            .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores    = &renderFinished[imageIndex],
            .swapchainCount     = 1,
            .pSwapchains        = &swapchain,
            .pImageIndices      = &imageIndex,
        };
        VkResult presented;
        {
            engine::profile::Scope timer(profiling, stats.frame.present_ms);
            presented = vkQueuePresentKHR(queue, &presentInfo);
        }
        if (capture) {
            VK_TRY(vkWaitForFences(device, 1, &inFlight, VK_TRUE, UINT64_MAX));
            void* pixels = nullptr;
            VK_TRY(vkMapMemory(device, readback.memory, 0, VK_WHOLE_SIZE, 0, &pixels));
            const bool saved =
                platform::save_bgra(capture, swapchainExtent.width, swapchainExtent.height, pixels);
            vkUnmapMemory(device, readback.memory);
            if (!saved) return VK_ERROR_UNKNOWN;
        }
        if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR)
            return rebuild();
        if (presented == VK_SUCCESS && acquired == VK_SUBOPTIMAL_KHR) return rebuild();
        return presented;
    }

    void drawShadow(std::span<const engine::Draw> draws) {
        constexpr auto size  = gpu::shadowSize;
        const auto image     = resources.shadow.handle;
        constexpr auto tests = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                               VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
                        0, tests,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);
        const VkRenderingAttachmentInfo depth{
            .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = resources.shadow.view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue  = {.depthStencil = {1, 0}}};
        const VkRect2D area{{0, 0}, {size, size}};
        const VkRenderingInfo info{.sType            = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                   .renderArea       = area,
                                   .layerCount       = 1,
                                   .pDepthAttachment = &depth};
        vkCmdBeginRendering(commandBuffer, &info);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline);
        const VkViewport viewport{0, 0, float(size), float(size), 0, 1};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &area);
        if (lighting.shadows) {
            for (const auto& item : draws)
                resources.draw(pipelineLayout, item);
            instances.draw(true, [&](const engine::Draw& item, gpu::Batch batch) {
                resources.draw(pipelineLayout, item, batch);
            });
        }
        vkCmdEndRendering(commandBuffer);
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, tests,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    }

    void toneMap(uint32_t index) {
        transitionImage(
            commandBuffer, resources.hdr.handle, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        const VkRenderingAttachmentInfo color{
            .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = swapchainImageViews[index],
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp      = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp     = VK_ATTACHMENT_STORE_OP_STORE};
        const VkRenderingInfo info{.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                   .renderArea           = {{0, 0}, swapchainExtent},
                                   .layerCount           = 1,
                                   .colorAttachmentCount = 1,
                                   .pColorAttachments    = &color};
        vkCmdBeginRendering(commandBuffer, &info);
        const auto resolve = effects[lighting.effect.slot].resolve;
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          resolve ? resolve : effects.front().resolve);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        vkCmdEndRendering(commandBuffer);
    }

    VkResult recordCommandBuffer(uint32_t imageIndex, std::span<const engine::Draw> draws,
                                 VkBuffer readback) {
        VK_TRY(vkResetCommandBuffer(commandBuffer, 0));
        const VkCommandBufferBeginInfo beginInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        VK_TRY(vkBeginCommandBuffer(commandBuffer, &beginInfo));
        if (timestamps) {
            vkCmdResetQueryPool(commandBuffer, timestamps, 0, 2);
            vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, timestamps, 0);
        }

        if (scene) {
            vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                                    0, 1, &resources.frameSet, 0, nullptr);
            instances.dispatch(commandBuffer);
            vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                                    2, 1, &instances.set, 0, nullptr);
            drawShadow(draws);
            transitionImage(commandBuffer, resources.hdr.handle, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        }
        VkImage image = swapchainImages[imageIndex];

        // UNDEFINED -> COLOR_ATTACHMENT: we don't care about old contents, we're clearing
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

        if (scene)
            transitionImage(commandBuffer, resources.depth.handle, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                            VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                            VK_IMAGE_ASPECT_DEPTH_BIT);
        const VkRenderingAttachmentInfo depthAttachment{
            .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = resources.depth.view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp     = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .clearValue  = {.depthStencil = {1, 0}}};
        const VkRenderingAttachmentInfo colorAttachment{
            .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = scene ? resources.hdr.view : swapchainImageViews[imageIndex],
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,   // start by clearing to clearValue
            .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,  // keep the result so it can be shown
            .clearValue  = {.color = {.float32 = {0.1f, 0.1f, 0.12f, scene ? 0.f : 1.f}}},
        };
        const VkRenderingInfo renderingInfo{
            .sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea           = {.offset = {0, 0}, .extent = swapchainExtent},
            .layerCount           = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments    = &colorAttachment,
            .pDepthAttachment     = scene ? &depthAttachment : nullptr,
        };

        vkCmdBeginRendering(commandBuffer, &renderingInfo);

        const VkViewport viewport{
            .x        = 0.0f,
            .y        = 0.0f,
            .width    = static_cast<float>(swapchainExtent.width),
            .height   = static_cast<float>(swapchainExtent.height),
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        const VkRect2D scissor{.offset = {0, 0}, .extent = swapchainExtent};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

        if (scene) {
            VkPipeline bound{};
            auto issue = [&](const engine::Draw& item, gpu::Batch batch) {
                const auto slot = item.material.effect.value_or(lighting.effect).slot;
                auto surface    = effects[slot].surface;
                if (!surface) surface = effects.front().surface;
                if (surface != bound) {
                    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, surface);
                    bound = surface;
                }
                resources.draw(pipelineLayout, item, batch);
            };
            for (const auto& item : draws)
                issue(item, {});
            instances.draw(false, issue);
        } else {
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              effects.front().surface);
            vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        }
        vkCmdEndRendering(commandBuffer);

        if (scene) toneMap(imageIndex);

        if (readback) {
            transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy copy{
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageExtent      = {swapchainExtent.width, swapchainExtent.height, 1}};
            vkCmdCopyImageToBuffer(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   readback, 1, &copy);
            transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
        } else
            transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);

        if (timestamps)
            vkCmdWriteTimestamp2(commandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, timestamps,
                                 1);
        VK_TRY(vkEndCommandBuffer(commandBuffer));
        return VK_SUCCESS;
    }

    ~VulkanState() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (timestamps) vkDestroyQueryPool(device, timestamps, nullptr);
            releasePipelines();
            releaseTargets();
            vkDestroyCommandPool(device, commandPool, nullptr);
            instances.clear(device);
            resources.clear();
            vkDestroyDevice(device, nullptr);
        }
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (messenger) destroyMessenger(instance, messenger, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
    }
};

#undef VK_TRY

Renderer::Renderer()  = default;
Renderer::~Renderer() = default;

VkResult renderer_init(Renderer& renderer, platform::Window* window) {
    if (!window || renderer.state) return VK_ERROR_INITIALIZATION_FAILED;
    auto state        = std::make_unique<VulkanState>();
    state->window     = window;
    const auto result = state->init();
    if (result == VK_SUCCESS) renderer.state = std::move(state);
    return result;
}

VkResult renderer_draw_frame(Renderer& renderer) {
    if (!renderer.state) return VK_ERROR_INITIALIZATION_FAILED;
    return renderer.state->drawFrame();
}

void renderer_shutdown(Renderer& renderer) {
    renderer.state.reset();
}

namespace engine {
struct Engine::Impl {
    platform::Window* window = nullptr;
    std::unique_ptr<VulkanState> state;
    ~Impl() {
        state.reset();
        if (window) platform::destroy_window(window);
    }
};
Engine::Engine()  = default;
Engine::~Engine() = default;
bool Engine::open(int width, int height, const char* title,
                  std::span<const EffectProgram> effects) {
    if (impl || width <= 0 || height <= 0 || !title) return false;
    for (const auto& program : effects) {
        if (program.surface.empty() && program.resolve.empty()) return false;
        if (program.packed && (program.surface.empty() || program.resolve.empty())) return false;
    }
    auto next    = std::make_unique<Impl>();
    next->window = platform::create_window(width, height, title);
    if (!next->window) return false;
    next->state         = std::make_unique<VulkanState>();
    next->state->window = next->window;
    next->state->scene  = true;
    for (const auto& program : effects)
        next->state->effects.push_back({program});
    const auto result = next->state->init();
    if (result != VK_SUCCESS) {
        std::cerr << "Renderer initialization failed (" << result << ")\n";
        return false;
    }
    impl = std::move(next);
    return true;
}
bool Engine::enable_profiling() {
    return impl && impl->state->enableProfiling() == VK_SUCCESS;
}
profile::RendererStats Engine::stats() const {
    if (!impl) return {};
    const auto& state    = *impl->state;
    auto result          = state.stats;
    result.width         = state.swapchainExtent.width;
    result.height        = state.swapchainExtent.height;
    result.device_memory = state.resources.allocations;
    result.assets        = state.resources.resident();
    return result;
}
bool Engine::poll(Input& input) {
    if (!impl) return false;
    platform::poll_events(impl->window, &input);
    return !platform::should_close(impl->window);
}
Mesh Engine::load_mesh(const char* path) {
    return impl ? impl->state->assets.loadMesh(path) : Mesh{};
}
Texture Engine::load_texture(const char* path) {
    return impl ? impl->state->assets.loadTexture(path) : Texture{};
}
std::vector<Draw> Engine::load_model(const char* path) {
    if (!impl) return {};
    return impl->state->assets.loadModel(path);
}
bool Engine::release_assets() {
    return impl && impl->state->assets.release();
}
bool Engine::render(const Camera& camera, std::span<const Draw> objects, PointLight light,
                    Lighting lighting, const char* capture, const InstanceScene& instances) {
    if (!impl) return false;
    if (dot(lighting.sun_direction, lighting.sun_direction) < 1e-8f || lighting.exposure < 0 ||
        !(lighting.shadow_extent > 0))
        return false;
    const auto& effects = impl->state->effects;
    if (lighting.effect.slot >= effects.size()) return false;
    const bool packed = effects[lighting.effect.slot].program.packed;
    auto valid        = [&](const Draw& item) {
        // A packed frame and its resolve must agree on the meaning of every pixel.
        if (const auto selected = item.material.effect) {
            if (packed || selected->slot >= effects.size() ||
                effects[selected->slot].program.packed)
                return false;
        }
        return impl->state->assets.owns(item.mesh, item.material.texture) && item.scale.x &&
               item.scale.y && item.scale.z;
    };
    for (const auto& item : objects)
        if (!valid(item)) return false;
    if (!instances.instances.empty()) {
        // Bound all indexing before touching GPU memory or acquiring a swapchain image.
        if (instances.instances.size() > 65535u * 64 || instances.models.size() > 65535 ||
            instances.occluders.size() > 65535 || instances.poses.size() > (1u << 21) ||
            (instances.joints == 0) != instances.poses.empty() ||
            (instances.joints && instances.poses.size() % instances.joints))
            return false;
        for (const auto& model : instances.models) {
            if (!(model.radius > 0) || !(model.lod_distance >= 0)) return false;
            for (const Draw* item : {&model.near_mesh, &model.far_mesh}) {
                if (!valid(*item)) return false;
                if (instances.joints &&
                    impl->state->resources.mesh(item->mesh).maxJoint >= instances.joints)
                    return false;
            }
        }
        const size_t poses = instances.joints ? instances.poses.size() / instances.joints : 1;
        for (const auto& inst : instances.instances)
            if (inst.model >= instances.models.size() || inst.pose >= poses || !(inst.scale > 0))
                return false;
    }
    impl->state->lighting = lighting;
    const auto result     = impl->state->drawFrame(camera, objects, light, capture, instances);
    if (result != VK_SUCCESS) std::cerr << "Draw failed (" << result << ")\n";
    return result == VK_SUCCESS;
}
}  // namespace engine
