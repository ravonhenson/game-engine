# Entity component system

The [world](include/engine/world.h) owns an [entity pool](include/engine/entity.h), a [component registry](include/engine/components.h) and chunked storage. Link the C++20 `engine_ecs` target. A world runs on one thread. Games choose the order of systems and supply the components.

## Using a world

```cpp
#include "engine/world.h"

struct Position { int x, z; };
struct Velocity { int x, z; };
struct AtGate {};

int main() {
    engine::World world;
    auto unit = world.create(Position{3, -2}, Velocity{0, 2});
    world.each<Position, const Velocity>(
        [&](engine::Entity e, Position& p, const Velocity& v) {
            p.x += v.x;
            p.z += v.z;
            if (p.z >= 0) {
                world.remove<Velocity>(e);
                world.set(e, AtGate{});
            }
        });
    return world.get<AtGate>(unit) && !world.get<Velocity>(unit) ? 0 : 1;
}
```

- `each<T...>` visits every matching row. `each<>` visits all entities. Use `const T` for read access. `each_chunk<T...>` calls the visitor once per occupied chunk with a `std::span<const engine::Entity>` and a `std::span<T>` per requested component in argument order.
- `get<T>(e)` returns a borrowed pointer or null for an absent component or stale handle. Reacquire pointers after structural changes. Keep chunk spans within their callback.
- `set(e, value)` adds or replaces a component. Removing an absent component or targeting a stale handle does nothing. Destroying an entity invalidates its handle.
- Outside queries, commands take effect immediately. During queries, the world copies the arguments to `create`, `set`, `remove` and `destroy` and applies commands in issue order after the outermost query. A queued spawn reserves a handle for later commands. It becomes visible through `alive`, `size` and queries when applied. Writes through component references are immediate.
- If a visitor throws, the world discards commands queued by that invocation and releases its reserved handles. Direct writes remain. If applying a batch fails, previously applied commands remain in effect and the world discards the remainder.

## What the decision means

An archetype groups entities with exactly the same component types. Each 16 KiB chunk has a column of entity handles and one contiguous column per component type. All columns use the same row index. The [storage study](../../research/ECS.md) used a single chunk size, so this remains a tuning choice.

| Archetype | Columns | Matched by a position and velocity query |
| --- | --- | --- |
| A | Entity, Position, Velocity | Yes |
| B | Entity, Position, Velocity, Health | Yes |
| C | Entity, Position, Health | No |

A movement system walks the position and velocity columns of A and B in storage order. Taking damage changes a value in B. Removing Health moves the entity from B to A. The world caches this transition in both directions. It fills a gap with the last occupied row of the source archetype and repairs the moved entity's location. Each archetype retains at most one empty chunk for reuse.

## Identity and ordering

- Each world owns one pool. A handle contains a 32-bit index and a 32-bit generation. Reusing an index invalidates older generations. Different worlds can issue identical handles.
- The world must update its location map whenever an entity changes rows. An entity keeps its handle when moving between chunks or archetypes.
- Games define ownership. Persistent and replicated objects can carry separate IDs. Physical rows and world-local handles stay out of durable identity.
- Order-sensitive game rules must specify their own order. Siege resolves collisions in rotating player-ID order. Moving entities between chunks must preserve that priority and the [recorded checksums](../../research/SIMULATION.md).

## Component registration

The world registers components automatically. Games can define complete, unqualified, trivially copyable types without modifying the engine. An inventory component can hold a handle to storage owned by the game. Components containing a `std::vector` or `std::string` fail the compile-time constraint. To inspect a layout independently, use the registry directly.

```cpp
#include "engine/components.h"

struct Position { std::int32_t x, z; };
struct Velocity { std::int32_t x, z; };

engine::ComponentRegistry registry;
const auto position = registry.register_component<Position>();
const auto& moving = registry.layout<Position, Velocity>();
const auto* column = moving.find(position.id);
```

`layout` registers missing types and caches layouts by sorted component IDs. Reversing the order of the types returns the same layout. Resolve layouts during setup and keep references for the lifetime of the registry. IDs are local to that registry and depend on registration order. Keep them out of saves and network messages.

Each layout includes an implicit `ComponentId::entity` column. In the example, the handle, position and velocity use eight bytes each. The chunk holds 682 rows with 16 bytes left over. Column offsets assume the chunk base meets `moving.alignment`. Placing columns in descending alignment order avoids padding between columns. Look up offsets by ID because physical order can differ from template argument order.

Repeated types in one layout raise `std::invalid_argument`. A row that exceeds the chunk budget raises `std::length_error`. The [component tests](../../tests/components.cpp) cover both failures, independent registries, empty archetypes, exact fits and 64-byte alignment.
