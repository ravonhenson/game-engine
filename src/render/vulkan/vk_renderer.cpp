#include "render/vulkan/vk_renderer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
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
        const auto path = std::format("{}/{}", kShaderDir, filename);
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = file.tellg();
        if (size <= 0 || size % sizeof(uint32_t)) {
            std::cerr << "Missing or invalid shader " << path << '\n';
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        std::vector<uint32_t> words(size / sizeof(uint32_t));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(words.data()), size))
            return VK_ERROR_INITIALIZATION_FAILED;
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
                     VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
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
        .subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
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
    VkPipeline pipeline             = VK_NULL_HANDLE;

    VkCommandPool commandPool     = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;

    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    std::vector<VkSemaphore> renderFinished;  // one per swapchain image
    VkFence inFlight = VK_NULL_HANDLE;

    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger = nullptr;

    VkResult init() {
        VK_TRY(createInstance());
        surface = platform::create_surface(window, instance);
        if (!surface) return VK_ERROR_SURFACE_LOST_KHR;
        VK_TRY(pickPhysicalDevice());
        VK_TRY(createLogicalDevice());
        VK_TRY(createSwapchain());
        VK_TRY(createGraphicsPipeline());
        VK_TRY(createCommandBuffer());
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
                physicalDevice = candidate;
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
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && canPresent) {
                found = i;
                break;
            }
        }
        if (!found) return VK_ERROR_INITIALIZATION_FAILED;
        queueFamily = *found;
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

        const VkSwapchainCreateInfoKHR createInfo{
            .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
            .surface          = surface,
            .minImageCount    = imageCount,
            .imageFormat      = surfaceFormat.format,
            .imageColorSpace  = surfaceFormat.colorSpace,
            .imageExtent      = swapchainExtent,
            .imageArrayLayers = 1,
            .imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,  // we render straight into it
            .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,            // used by one queue family
            .preTransform     = capabilities.currentTransform,
            .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
            .presentMode = VK_PRESENT_MODE_FIFO_KHR,  // vsync; the only mode guaranteed to exist
            .clipped     = VK_TRUE,
        };
        VK_TRY(vkCreateSwapchainKHR(device, &createInfo, nullptr, &swapchain));
        swapchainFormat = surfaceFormat.format;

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
        Shader vertShader{device}, fragShader{device};
        VK_TRY(vertShader.load("triangle.vert.spv"));
        VK_TRY(fragShader.load("triangle.frag.spv"));

        const std::array stages = {
            VkPipelineShaderStageCreateInfo{
                .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage  = VK_SHADER_STAGE_VERTEX_BIT,
                .module = vertShader.module,
                .pName  = "main",
            },
            VkPipelineShaderStageCreateInfo{
                .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage  = VK_SHADER_STAGE_FRAGMENT_BIT,
                .module = fragShader.module,
                .pName  = "main",
            },
        };

        // No vertex buffers yet: positions are hardcoded in the vertex shader
        const VkPipelineVertexInputStateCreateInfo vertexInput{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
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
        const VkPipelineColorBlendStateCreateInfo colorBlending{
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

        // Describes resources shaders can access (uniforms, textures). None yet.
        const VkPipelineLayoutCreateInfo layoutInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        };
        VK_TRY(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &pipelineLayout));

        // Dynamic rendering: instead of a render pass, tell the pipeline the attachment formats
        const VkPipelineRenderingCreateInfo renderingInfo{
            .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .colorAttachmentCount    = 1,
            .pColorAttachmentFormats = &swapchainFormat,
        };

        const VkGraphicsPipelineCreateInfo createInfo{
            .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .pNext               = &renderingInfo,
            .stageCount          = static_cast<uint32_t>(stages.size()),
            .pStages             = stages.data(),
            .pVertexInputState   = &vertexInput,
            .pInputAssemblyState = &inputAssembly,
            .pViewportState      = &viewportState,
            .pRasterizationState = &rasterizer,
            .pMultisampleState   = &multisampling,
            .pColorBlendState    = &colorBlending,
            .pDynamicState       = &dynamicState,
            .layout              = pipelineLayout,
        };
        VK_TRY(
            vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &createInfo, nullptr, &pipeline));
        return VK_SUCCESS;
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

    // Drawing a frame
    // wait for last frame -> acquire image -> record commands -> submit -> present
    // -----------------------------------------------------------------------------------------
    VkResult drawFrame() {
        // Wait until the GPU is done with the previous frame's command buffer
        VK_TRY(
            vkWaitForFences(device, 1, &inFlight, VK_TRUE, std::numeric_limits<uint64_t>::max()));

        // Borrow an image; imageAvailable is signaled once it's actually free to draw into.
        // SUBOPTIMAL still works; a resizable window would recreate the swapchain here.
        uint32_t imageIndex = 0;
        const VkResult acquired =
            vkAcquireNextImageKHR(device, swapchain, std::numeric_limits<uint64_t>::max(),
                                  imageAvailable, VK_NULL_HANDLE, &imageIndex);
        if (acquired != VK_SUBOPTIMAL_KHR) VK_TRY(acquired);

        VK_TRY(recordCommandBuffer(imageIndex));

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
        VK_TRY(vkQueueSubmit2(queue, 1, &submitInfo, inFlight));

        // Hand the image back to be shown once rendering has finished
        const VkPresentInfoKHR presentInfo{
            .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores    = &renderFinished[imageIndex],
            .swapchainCount     = 1,
            .pSwapchains        = &swapchain,
            .pImageIndices      = &imageIndex,
        };
        const VkResult presented = vkQueuePresentKHR(queue, &presentInfo);
        if (presented != VK_SUBOPTIMAL_KHR) VK_TRY(presented);
        return VK_SUCCESS;
    }

    VkResult recordCommandBuffer(uint32_t imageIndex) {
        VK_TRY(vkResetCommandBuffer(commandBuffer, 0));
        const VkCommandBufferBeginInfo beginInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        VK_TRY(vkBeginCommandBuffer(commandBuffer, &beginInfo));

        VkImage image = swapchainImages[imageIndex];

        // UNDEFINED -> COLOR_ATTACHMENT: we don't care about old contents, we're clearing
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

        const VkRenderingAttachmentInfo colorAttachment{
            .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = swapchainImageViews[imageIndex],
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,   // start by clearing to clearValue
            .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,  // keep the result so it can be shown
            .clearValue  = {.color = {.float32 = {0.1f, 0.1f, 0.12f, 1.0f}}},
        };
        const VkRenderingInfo renderingInfo{
            .sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea           = {.offset = {0, 0}, .extent = swapchainExtent},
            .layerCount           = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments    = &colorAttachment,
        };

        vkCmdBeginRendering(commandBuffer, &renderingInfo);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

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

        vkCmdDraw(commandBuffer, 3, 1, 0, 0);  // 3 vertices, 1 instance
        vkCmdEndRendering(commandBuffer);

        // COLOR_ATTACHMENT -> PRESENT_SRC: the layout the presentation engine expects
        transitionImage(commandBuffer, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);

        VK_TRY(vkEndCommandBuffer(commandBuffer));
        return VK_SUCCESS;
    }

    ~VulkanState() {
        if (device) {
            vkDeviceWaitIdle(device);
            vkDestroyFence(device, inFlight, nullptr);
            for (VkSemaphore semaphore : renderFinished)
                vkDestroySemaphore(device, semaphore, nullptr);
            vkDestroySemaphore(device, imageAvailable, nullptr);
            vkDestroyCommandPool(device, commandPool, nullptr);  // frees its command buffers too
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            for (VkImageView view : swapchainImageViews)
                vkDestroyImageView(device, view, nullptr);
            vkDestroySwapchainKHR(device, swapchain,
                                  nullptr);  // owns the images; don't destroy them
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
