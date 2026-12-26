#pragma once
#include <vulkan/vulkan.h>

#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace gpu {
constexpr std::string_view kShaderDir = SHADER_DIR;  // set by CMake
struct Shader {
    explicit Shader(VkDevice device) : device(device) {}
    Shader(const Shader&)            = delete;
    Shader& operator=(const Shader&) = delete;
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

}  // namespace gpu
