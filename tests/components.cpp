#include "engine/components.h"

#include <array>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace engine;

struct Position {
    int x, z;
};
struct Velocity {
    int x, z;
};
struct Inventory {
    std::uint32_t handle;
};
struct OwnedInventory {
    std::vector<int> items;
};
struct alignas(64) Transform {
    float matrix[16];
};

template <typename T>
concept Registrable = requires(ComponentRegistry& registry) {
    registry.register_component<T>();
    registry.layout<T>();
};

static_assert(Registrable<Position> && Registrable<Inventory> && Registrable<Transform>);
static_assert(!Registrable<std::string> && !Registrable<OwnedInventory>);
static_assert(!Registrable<Entity> && !Registrable<Position&> && !Registrable<const Position>);
static_assert(!Registrable<int[]>);

bool valid_columns(const ChunkLayout& layout) {
    if (!layout.capacity || !layout.alignment) return false;
    std::size_t end = 0, row_bytes = 0;
    for (const auto& [type, offset] : layout.columns) {
        if (offset < end || layout.alignment % type.alignment || offset % type.alignment)
            return false;
        end = offset + type.size * layout.capacity;
        row_bytes += type.size;
    }
    return end <= ChunkLayout::bytes && row_bytes * (layout.capacity + 1) > ChunkLayout::bytes;
}
}  // namespace

int main() {
    ComponentRegistry world;
    const auto pos = world.register_component<Position>();
    const auto vel = world.register_component<Velocity>();
    if (pos.id == vel.id || pos.id == ComponentId::entity ||
        world.register_component<Position>().id != pos.id)
        return 1;
    if (pos.size != sizeof(Position) || pos.alignment != alignof(Position)) return 2;

    ComponentRegistry other;
    if (other.register_component<Velocity>().id != pos.id) return 3;

    const auto& moving = world.layout<Position, Velocity>();
    if (!valid_columns(moving) || moving.columns.size() != 3 || !moving.find(pos.id) ||
        !moving.find(vel.id) || !moving.find(ComponentId::entity))
        return 4;
    const auto& empty = world.layout<>();
    if (empty.columns.size() != 1 || empty.find(pos.id) ||
        empty.capacity != ChunkLayout::bytes / sizeof(Entity))
        return 5;

    const auto& mixed = world.layout<char, Position, Transform, short>();
    if (!valid_columns(mixed) || mixed.alignment != alignof(Transform)) return 6;
    const auto* transform = mixed.find(world.register_component<Transform>().id);
    if (!transform || transform->type.alignment != alignof(Transform)) return 7;
    if (&world.layout<Velocity, Position>() != &moving) return 8;

    using Exact        = std::array<std::byte, ChunkLayout::bytes - sizeof(Entity)>;
    const auto& single = world.layout<Exact>();
    if (single.capacity != 1 || !valid_columns(single)) return 9;
    try {
        (void)world.layout<Exact, char>();
        return 10;
    } catch (const std::length_error&) {
    }
    try {
        (void)world.layout<Position, Position>();
        return 11;
    } catch (const std::invalid_argument&) {
    }
    return &world.layout<Exact>() == &single ? 0 : 12;
}
