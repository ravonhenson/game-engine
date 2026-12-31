#include "vulkan/context.h"

#include <algorithm>
#include <array>
#include <format>
#include <iostream>
#include <string_view>
#include <vector>

#include "vulkan/check.h"
#include "vulkan/resources.h"

namespace gpu {
namespace {
constexpr std::string_view kPortabilitySubset = "VK_KHR_portability_subset";
constexpr std::array rayExtensions{VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                   VK_KHR_RAY_QUERY_EXTENSION_NAME,
                                   VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};

// On multi-adapter systems prefer ray queries only when the application opts in.
// Vulkan 1.3 already provides the buffer address and descriptor indexing APIs.
bool supportsRays(VkPhysicalDevice gpu, const std::vector<VkExtensionProperties>& extensions) {
    for (const auto* required : rayExtensions)
        if (!std::ranges::any_of(extensions, [&](const auto& e) {
                return std::string_view(e.extensionName) == required;
            }))
            return false;

    VkPhysicalDeviceRayQueryFeaturesKHR query{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &query};
    VkPhysicalDeviceVulkan12Features v12{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &acceleration};
    VkPhysicalDeviceFeatures2 features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                       .pNext = &v12};
    vkGetPhysicalDeviceFeatures2(gpu, &features);
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(gpu, VK_FORMAT_R32G32B32_SFLOAT, &format);
    return query.rayQuery && acceleration.accelerationStructure && v12.bufferDeviceAddress &&
           v12.shaderSampledImageArrayNonUniformIndexing &&
           v12.descriptorBindingVariableDescriptorCount && v12.runtimeDescriptorArray &&
           (format.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR);
}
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

}  // namespace

VkResult Context::init(platform::Window* owner, bool scene, engine::profile::RendererStats& stats,
                       bool validation, bool probeRays) {
    window = owner;
    VK_TRY(createInstance(validation));
    surface = platform::create_surface(window, instance);
    if (!surface) return VK_ERROR_SURFACE_LOST_KHR;
    // A failed optional feature request must leave ordinary rendering available.
    if (scene && probeRays) {
        const auto result = pickPhysicalDevice(scene, stats, true);
        if (result != VK_SUCCESS && result != VK_ERROR_FEATURE_NOT_PRESENT) return result;
        stats.ray_queries = result == VK_SUCCESS;
    }
    if (!stats.ray_queries) VK_TRY(pickPhysicalDevice(scene, stats, false));
    VK_TRY(createLogicalDevice(stats));
    const VkSemaphoreTypeCreateInfo type{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                         .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    const VkSemaphoreCreateInfo semaphore{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                                          .pNext = &type};
    VK_TRY(vkCreateSemaphore(device, &semaphore, nullptr, &completed));
    const VkCommandPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                       .queueFamilyIndex = queueFamily};
    return vkCreateCommandPool(device, &pool, nullptr, &commandPool);
}

Context::~Context() {
    if (device) {
        vkDestroyCommandPool(device, commandPool, nullptr);
        vkDestroySemaphore(device, completed, nullptr);
        vkDestroyDevice(device, nullptr);
    }
    if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
    if (messenger) destroyMessenger(instance, messenger, nullptr);
    if (instance) vkDestroyInstance(instance, nullptr);
}
VkResult Context::createInstance(bool validation) {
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

    if (validation) extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    VkInstanceCreateFlags flags = 0;
#ifdef __APPLE__
    extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif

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
        .sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pNext                   = validation ? &debugInfo : nullptr,
        .flags                   = flags,
        .pApplicationInfo        = &appInfo,
        .enabledLayerCount       = validation ? static_cast<uint32_t>(layers.size()) : 0u,
        .ppEnabledLayerNames     = validation ? layers.data() : nullptr,
        .enabledExtensionCount   = static_cast<uint32_t>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    VK_TRY(vkCreateInstance(&createInfo, nullptr, &instance));
    if (!validation) return VK_SUCCESS;
    const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
    destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
    if (!createMessenger || !destroyMessenger) return VK_ERROR_EXTENSION_NOT_PRESENT;
    return createMessenger(instance, &debugInfo, nullptr, &messenger);
}
// Physical device + queue family
VkResult Context::pickPhysicalDevice(bool scene, engine::profile::RendererStats& stats, bool rays) {
    std::vector<VkPhysicalDevice> candidates;
    VK_TRY(enumerate(candidates, vkEnumeratePhysicalDevices, instance));
    for (VkPhysicalDevice candidate : candidates) {
        VkPhysicalDeviceDriverProperties driver{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
        };
        VkPhysicalDeviceProperties2 properties{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &driver,
        };
        vkGetPhysicalDeviceProperties2(candidate, &properties);

        if (properties.properties.apiVersion < VK_API_VERSION_1_3) continue;
        VkPhysicalDeviceTimelineSemaphoreFeatures timeline{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
        VkPhysicalDeviceVulkan13Features features13{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
            .pNext = &timeline,
        };
        VkPhysicalDeviceFeatures2 features{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
            .pNext = &features13,
        };
        vkGetPhysicalDeviceFeatures2(candidate, &features);
        if (!timeline.timelineSemaphore || !features13.synchronization2 ||
            !features13.dynamicRendering)
            continue;

        std::vector<VkExtensionProperties> available;
        VK_TRY(enumerate(available, vkEnumerateDeviceExtensionProperties, candidate, nullptr));
        if (!std::ranges::any_of(available, [](const auto& e) {
                return std::string_view(e.extensionName) == VK_KHR_SWAPCHAIN_EXTENSION_NAME;
            }))
            continue;

        if (rays && !supportsRays(candidate, available)) continue;
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
        for (uint32_t i = 0; i < families.size(); ++i) {
            VkBool32 canPresent = VK_FALSE;
            VK_TRY(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &canPresent));
            if (!canPresent || !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) ||
                (scene && !(families[i].queueFlags & VK_QUEUE_COMPUTE_BIT)))
                continue;
            physicalDevice            = candidate;
            queueFamily               = i;
            stats.timestamp_bits      = families[i].timestampValidBits;
            stats.timestamp_period_ns = properties.properties.limits.timestampPeriod;
            std::cout << std::format("GPU: {} ({} {})\n", properties.properties.deviceName,
                                     driver.driverName, driver.driverInfo);
            return VK_SUCCESS;
        }
    }
    return rays ? VK_ERROR_FEATURE_NOT_PRESENT : VK_ERROR_INITIALIZATION_FAILED;
}
VkResult Context::createLogicalDevice(engine::profile::RendererStats& stats) {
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

    VkPhysicalDeviceVulkan12Features supported{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                       .pNext = &supported};
    vkGetPhysicalDeviceFeatures2(physicalDevice, &features);
    const auto& availableFeatures = features.features;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice, &properties);
    stats.gpu_geometry =
        availableFeatures.multiDrawIndirect && availableFeatures.drawIndirectFirstInstance &&
        supported.drawIndirectCount && properties.limits.maxDrawIndirectCount >= 128;
    const auto& limits = properties.limits;
    // The frame and ordinary texture sets remain in the shared pipeline
    // layout. Reserve space for their samplers, uniform and storage bindings.
    constexpr auto maps = texturePageDescriptors + 11u + assets::map_count;
    stats.indexed_textures =
        stats.gpu_geometry && supported.shaderSampledImageArrayNonUniformIndexing &&
        limits.maxPerStageDescriptorSamplers >= maps &&
        limits.maxPerStageDescriptorSampledImages >= maps &&
        limits.maxDescriptorSetSamplers >= maps && limits.maxDescriptorSetSampledImages >= maps &&
        limits.maxPerStageResources >= maps + 4 && limits.maxBoundDescriptorSets >= 4;
    VkPhysicalDeviceVulkan12Features timeline{
        .sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .drawIndirectCount = stats.gpu_geometry,
        .shaderSampledImageArrayNonUniformIndexing = stats.indexed_textures,
        .timelineSemaphore                         = VK_TRUE};
    VkPhysicalDeviceRayQueryFeaturesKHR query{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, .rayQuery = VK_TRUE};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &query,
        .accelerationStructure = VK_TRUE};
    if (stats.ray_queries) {
        extensions.insert(extensions.end(), rayExtensions.begin(), rayExtensions.end());
        timeline.pNext                                     = &acceleration;
        timeline.bufferDeviceAddress                       = VK_TRUE;
        timeline.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        timeline.descriptorBindingVariableDescriptorCount  = VK_TRUE;
        timeline.runtimeDescriptorArray                    = VK_TRUE;
    }
    VkPhysicalDeviceVulkan13Features features13{
        .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .pNext            = &timeline,
        .synchronization2 = VK_TRUE,  // simpler barriers and submits
        .dynamicRendering = VK_TRUE,  // no VkRenderPass / VkFramebuffer objects
    };

    // BC uploads are optional. Unsupported devices receive decoded mip levels.
    VkPhysicalDeviceFeatures enabled{};
    enabled.multiDrawIndirect         = stats.gpu_geometry;
    enabled.drawIndirectFirstInstance = stats.gpu_geometry;
    enabled.textureCompressionBC      = availableFeatures.textureCompressionBC;
    enabled.samplerAnisotropy         = availableFeatures.samplerAnisotropy;
    const float priority              = 1.0f;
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
        .pEnabledFeatures        = &enabled,
    };
    VkDevice created{};
    const auto result = vkCreateDevice(physicalDevice, &createInfo, nullptr, &created);
    if (result != VK_SUCCESS) {
        if (!stats.ray_queries) return result;
        stats.ray_queries = false;
        return createLogicalDevice(stats);
    }
    device = created;
    vkGetDeviceQueue(device, queueFamily, 0, &queue);
    return VK_SUCCESS;
}
VkResult Context::allocate(FrameCommands& commands) {
    const VkCommandBufferAllocateInfo alloc{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                            .commandPool        = commandPool,
                                            .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                            .commandBufferCount = 2};
    VkCommandBuffer buffers[2];
    VK_TRY(vkAllocateCommandBuffers(device, &alloc, buffers));
    commands.graphics = buffers[0];
    commands.upload   = buffers[1];
    return VK_SUCCESS;
}

VkResult Context::wait(uint64_t submission) const {
    if (!submission) return VK_SUCCESS;
    const VkSemaphoreWaitInfo info{.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
                                   .semaphoreCount = 1,
                                   .pSemaphores    = &completed,
                                   .pValues        = &submission};
    return vkWaitSemaphores(device, &info, UINT64_MAX);
}

}  // namespace gpu
