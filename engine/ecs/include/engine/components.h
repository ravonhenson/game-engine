#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include "engine/entity.h"

namespace engine {
// Entity is the implicit owner column in every chunk.
template <typename T>
concept Component =
    requires { sizeof(T); } && std::is_object_v<T> && std::is_same_v<T, std::remove_cv_t<T>> &&
    !std::is_same_v<T, Entity> && std::is_trivially_copyable_v<T>;

enum class ComponentId : std::uint32_t { entity = 0 };

struct ComponentInfo {
    ComponentId id;
    std::size_t size, alignment;
};

struct ChunkLayout {
    static constexpr std::size_t bytes = 16 * 1024;
    struct Column {
        ComponentInfo type;
        std::size_t offset;  // Bytes from a chunk base aligned to layout.alignment.
    };
    std::size_t capacity, alignment;
    std::vector<Column> columns;

    [[nodiscard]] const Column* find(ComponentId id) const noexcept;
};

// One registry per world. Resolve types and layouts during setup, outside row loops.
class ComponentRegistry {
public:
    ComponentRegistry()                                    = default;
    ComponentRegistry(const ComponentRegistry&)            = delete;
    ComponentRegistry& operator=(const ComponentRegistry&) = delete;

    template <Component T>
    [[nodiscard]] ComponentInfo register_component() {
        return register_type(typeid(T), sizeof(T), alignof(T));
    }

    // Registers missing types. The returned layout lives as long as this registry.
    template <Component... Ts>
    [[nodiscard]] const ChunkLayout& layout() {
        return layout_for(std::array<ComponentInfo, sizeof...(Ts)>{register_component<Ts>()...});
    }

private:
    friend class World;
    ComponentInfo register_type(std::type_index type, std::size_t size, std::size_t alignment);
    const ChunkLayout& layout_for(std::span<const ComponentInfo> components);

    std::unordered_map<std::type_index, ComponentInfo> types_;
    std::map<std::vector<ComponentId>, ChunkLayout> layouts_;
    std::vector<ComponentId> signature_;
};
}  // namespace engine
