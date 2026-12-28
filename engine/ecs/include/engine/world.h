#pragma once

#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "engine/components.h"

namespace engine {
// A single-threaded owner of entities and their component storage.
class World {
public:
    template <Component... Ts>
    [[nodiscard]] Entity create(const Ts&... values) {
        const std::array<ComponentInfo, sizeof...(Ts)> types{registry_.register_component<Ts>()...};
        const std::array<const void*, sizeof...(Ts)> data{std::addressof(values)...};
        return spawn(registry_.layout_for(types), types, data);
    }

    [[nodiscard]] bool alive(Entity e) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    // Pointers are borrowed until the next structural change.
    template <Component T>
    [[nodiscard]] const T* get(Entity e) const {
        if (!alive(e)) return nullptr;
        const auto it = registry_.types_.find(typeid(T));
        if (it == registry_.types_.end()) return nullptr;
        const auto [table, row] = locations_[e.index];
        const auto* column      = table->layout.find(it->second.id);
        return column ? reinterpret_cast<const T*>(table->address(row, *column)) : nullptr;
    }

    template <Component T>
    [[nodiscard]] T* get(Entity e) {
        return const_cast<T*>(std::as_const(*this).get<T>(e));
    }

    // During a query, these operations and create() queue in issue order.
    // Direct writes to component references are visible immediately.
    template <Component T>
    void set(Entity e, const T& value) {
        change(e, registry_.register_component<T>(), std::addressof(value));
    }
    template <Component T>
    void remove(Entity e) {
        change(e, registry_.register_component<T>(), nullptr);
    }
    void destroy(Entity e);

    // Include every archetype containing the requested types. Resolve offsets
    // once per table, then visit only the occupied prefix of each chunk.
    template <typename... Ts, typename Fn>
        requires(Component<std::remove_const_t<Ts>> && ...)
    void each_chunk(Fn&& visit) {
        const std::array ids{ComponentId::entity,
                             registry_.register_component<std::remove_const_t<Ts>>().id...};
        const auto checkpoint = pending_.size();
        const auto bytes      = payload_.size();
        ++depth_;
        try {
            for (auto& table : tables_) {
                if (!table.count) continue;
                std::array<std::size_t, sizeof...(Ts) + 1> offsets;
                if (!table.match(ids, offsets)) continue;
                auto left = table.count;
                for (auto& chunk : table.chunks) {
                    if (!left) break;
                    const auto count = std::min(left, table.layout.capacity);
                    auto* base       = chunk.get();
                    [&]<std::size_t... I>(std::index_sequence<I...>) {
                        visit(
                            std::span<const Entity>(
                                reinterpret_cast<const Entity*>(base + offsets[0]), count),
                            std::span<Ts>(reinterpret_cast<Ts*>(base + offsets[I + 1]), count)...);
                    }(std::index_sequence_for<Ts...>{});
                    left -= count;
                }
            }
        } catch (...) {
            --depth_;
            discard(checkpoint, bytes);
            throw;
        }
        if (--depth_ == 0 && !pending_.empty()) flush();
    }

    template <typename... Ts, typename Fn>
        requires(Component<std::remove_const_t<Ts>> && ...)
    void each(Fn&& visit) {
        each_chunk<Ts...>([&](std::span<const Entity> owners, std::span<Ts>... columns) {
            for (std::size_t i = 0; i < owners.size(); ++i)
                visit(owners[i], columns[i]...);
        });
    }

private:
    struct FreeChunk {
        std::size_t alignment;
        void operator()(std::byte* data) const noexcept;
    };
    struct Table {
        explicit Table(const ChunkLayout& layout) : layout(layout) {}
        const ChunkLayout& layout;
        std::size_t count = 0;
        std::vector<std::unique_ptr<std::byte, FreeChunk>> chunks;
        std::unordered_map<ComponentId, Table*> transitions;

        bool match(std::span<const ComponentId> ids, std::span<std::size_t> offsets) const;
        std::byte* address(std::size_t row, const ChunkLayout::Column& column) const;
        std::size_t append();
    };
    struct Location {
        Table* table    = nullptr;
        std::size_t row = 0;
    };
    struct Command {
        enum Kind { Spawn, Set, Remove, Destroy } kind;
        Entity entity;
        ComponentInfo type{};
        const ChunkLayout* layout = nullptr;
        std::size_t offset        = 0;
    };

    Table& table_for(const ChunkLayout& layout);
    Table& transition(Table& from, ComponentInfo type, bool adding);
    Entity spawn(const ChunkLayout& layout, std::span<const ComponentInfo> types,
                 std::span<const void* const> values);
    Location place(Entity e, const ChunkLayout& layout);
    void erase(Location location);
    void change(Entity e, ComponentInfo type, const void* value);
    void flush();
    void discard(std::size_t checkpoint, std::size_t bytes);

    ComponentRegistry registry_;
    EntityPool pool_;
    std::deque<Table> tables_;
    std::unordered_map<const ChunkLayout*, Table*> by_layout_;
    std::vector<Location> locations_;
    std::size_t size_ = 0;
    unsigned depth_   = 0;
    std::vector<Command> pending_;
    std::vector<std::byte> payload_;
};
}  // namespace engine
