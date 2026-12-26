#pragma once
#include <cstdint>
#include <vector>

namespace engine {
// Valid only in the world that issued it. Two worlds can issue identical handles.
struct Entity {
    std::uint32_t index                  = 0;
    std::uint32_t generation             = 0;
    bool operator==(const Entity&) const = default;
};
static_assert(sizeof(Entity) == 8);

// One pool per world. Component storage can move independently of these slots.
class EntityPool {
public:
    EntityPool()                             = default;
    EntityPool(const EntityPool&)            = delete;
    EntityPool& operator=(const EntityPool&) = delete;

    [[nodiscard]] Entity create();
    [[nodiscard]] bool alive(Entity entity) const noexcept;
    [[nodiscard]] bool destroy(Entity entity) noexcept;

private:
    // Reuse empty slots as a linked list so destruction never allocates.
    static constexpr std::uint32_t occupied = UINT32_MAX;
    static constexpr std::uint32_t end      = occupied - 1;
    struct Slot {
        std::uint32_t generation = 1;
        std::uint32_t next       = occupied;
    };
    std::vector<Slot> slots_;
    std::uint32_t free_head_ = end;
};
}  // namespace engine
