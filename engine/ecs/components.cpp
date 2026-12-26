#include "engine/components.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace engine {
const ChunkLayout::Column* ChunkLayout::find(ComponentId id) const noexcept {
    for (const auto& column : columns)
        if (column.type.id == id) return &column;
    return nullptr;
}

ComponentInfo ComponentRegistry::register_type(std::type_index type, std::size_t size,
                                               std::size_t alignment) {
    if (auto it = types_.find(type); it != types_.end()) return it->second;
    if (types_.size() >= UINT32_MAX) throw std::length_error("component ID space exhausted");
    ComponentInfo info{static_cast<ComponentId>(types_.size() + 1), size, alignment};
    types_.emplace(type, info);
    return info;
}

const ChunkLayout& ComponentRegistry::layout_for(std::span<const ComponentInfo> components) {
    // Reuse the lookup key so spawning into a known layout needs no key allocation.
    signature_.clear();
    signature_.reserve(components.size());
    for (auto type : components)
        signature_.push_back(type.id);
    std::ranges::sort(signature_);
    if (std::ranges::adjacent_find(signature_) != signature_.end())
        throw std::invalid_argument("duplicate component in archetype");
    if (auto it = layouts_.find(signature_); it != layouts_.end()) return it->second;

    ChunkLayout layout{};
    layout.columns.reserve(components.size() + 1);
    layout.columns.push_back({{ComponentId::entity, sizeof(Entity), alignof(Entity)}, 0});
    std::size_t row_bytes = sizeof(Entity);
    for (auto type : components) {
        if (type.size > ChunkLayout::bytes - row_bytes)
            throw std::length_error("archetype cannot fit a single row in a chunk");
        row_bytes += type.size;
        layout.columns.push_back({type, 0});
    }

    // Alignments are powers of two and sizeof(T) is a multiple of alignof(T).
    // Widest alignment first keeps every following column aligned without padding.
    std::ranges::sort(layout.columns, [](const auto& a, const auto& b) {
        if (a.type.alignment != b.type.alignment) return a.type.alignment > b.type.alignment;
        return a.type.id < b.type.id;
    });
    layout.capacity    = ChunkLayout::bytes / row_bytes;
    layout.alignment   = layout.columns.front().type.alignment;
    std::size_t offset = 0;
    for (auto& column : layout.columns) {
        column.offset = offset;
        offset += layout.capacity * column.type.size;
    }
    return layouts_.emplace(signature_, std::move(layout)).first->second;
}
}  // namespace engine
