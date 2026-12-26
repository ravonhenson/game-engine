#pragma once
#include <vulkan/vulkan.h>

#include <vector>

namespace gpu {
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

}  // namespace gpu
