#include "engine/world.h"

#include <cstring>
#include <new>

namespace engine {
void World::FreeChunk::operator()(std::byte* data) const noexcept {
    ::operator delete(data, std::align_val_t{alignment});
}

bool World::Table::match(std::span<const ComponentId> ids, std::span<std::size_t> offsets) const {
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto* column = layout.find(ids[i]);
        if (!column) return false;
        offsets[i] = column->offset;
    }
    return true;
}

std::byte* World::Table::address(std::size_t row, const ChunkLayout::Column& column) const {
    return chunks[row / layout.capacity].get() + column.offset +
           (row % layout.capacity) * column.type.size;
}

std::size_t World::Table::append() {
    if (count == layout.capacity * chunks.size()) {
        const auto alignment = std::max<std::size_t>(64, layout.alignment);
        std::unique_ptr<std::byte, FreeChunk> chunk(
            static_cast<std::byte*>(::operator new(ChunkLayout::bytes, std::align_val_t{alignment})),
            FreeChunk{alignment});
        chunks.push_back(std::move(chunk));
    }
    return count++;
}

World::Table& World::table_for(const ChunkLayout& layout) {
    // The registry interns layouts. Keep tables in creation order for iteration.
    auto& table = by_layout_[&layout];
    if (!table) table = &tables_.emplace_back(layout);
    return *table;
}

World::Table& World::transition(Table& from, ComponentInfo type, bool adding) {
    if (auto it = from.transitions.find(type.id); it != from.transitions.end()) return *it->second;
    std::vector<ComponentInfo> types;
    for (const auto& column : from.layout.columns) {
        if (column.type.id != ComponentId::entity && column.type.id != type.id)
            types.push_back(column.type);
    }
    if (adding) types.push_back(type);
    auto& to = table_for(registry_.layout_for(types));
    from.transitions.emplace(type.id, &to);
    to.transitions.emplace(type.id, &from);
    return to;
}

bool World::alive(Entity e) const noexcept {
    return pool_.alive(e) && locations_[e.index].table != nullptr;
}

Entity World::spawn(const ChunkLayout& layout, std::span<const ComponentInfo> types,
                    std::span<const void* const> values) {
    const auto e      = pool_.create();
    const auto offset = payload_.size();
    try {
        if (e.index >= locations_.size()) locations_.resize(e.index + 1);
        if (!depth_) {
            auto [table, row] = place(e, layout);
            for (std::size_t i = 0; i < types.size(); ++i)
                std::memcpy(table->address(row, *layout.find(types[i].id)), values[i],
                            types[i].size);
            return e;
        }
        // Deferred values must outlive the callback. Pack in physical column order.
        for (const auto& column : layout.columns) {
            if (column.type.id == ComponentId::entity) continue;
            const auto it    = std::ranges::find(types, column.type.id, &ComponentInfo::id);
            const auto* data = static_cast<const std::byte*>(values[it - types.begin()]);
            payload_.insert(payload_.end(), data, data + column.type.size);
        }
        pending_.push_back({Command::Spawn, e, {}, &layout, offset});
    } catch (...) {
        payload_.resize(offset);
        (void)pool_.destroy(e);
        throw;
    }
    return e;
}

World::Location World::place(Entity e, const ChunkLayout& layout) {
    auto& table    = table_for(layout);
    const auto row = table.append();
    std::memcpy(table.address(row, *layout.find(ComponentId::entity)), &e, sizeof(e));
    locations_[e.index] = {&table, row};
    ++size_;
    return locations_[e.index];
}

void World::erase(Location location) {
    auto& table     = *location.table;
    const auto last = --table.count;
    if (location.row != last) {
        for (const auto& column : table.layout.columns) {
            auto* dest = table.address(location.row, column);
            std::memcpy(dest, table.address(last, column), column.type.size);
            if (column.type.id == ComponentId::entity)
                locations_[reinterpret_cast<const Entity*>(dest)->index] = location;
        }
    }
    // Keep one spare chunk for repeated crossings of a chunk boundary.
    const auto used = (table.count + table.layout.capacity - 1) / table.layout.capacity;
    if (table.chunks.size() > used + 1) table.chunks.pop_back();
}

void World::destroy(Entity e) {
    if (!pool_.alive(e)) return;
    if (depth_) {
        pending_.push_back({Command::Destroy, e});
        return;
    }
    erase(locations_[e.index]);
    locations_[e.index] = {};
    (void)pool_.destroy(e);
    --size_;
}

void World::change(Entity e, ComponentInfo type, const void* value) {
    if (!pool_.alive(e)) return;
    if (depth_) {
        const auto offset = payload_.size();
        if (value) {
            const auto* data = static_cast<const std::byte*>(value);
            payload_.insert(payload_.end(), data, data + type.size);
        }
        pending_.push_back({value ? Command::Set : Command::Remove, e, type, nullptr, offset});
        return;
    }
    const auto old       = locations_[e.index];
    const auto* existing = old.table->layout.find(type.id);
    if (existing && value) {
        std::memmove(old.table->address(old.row, *existing), value, type.size);
        return;
    }
    if (!existing && !value) return;

    auto& to       = transition(*old.table, type, value != nullptr);
    const auto row = to.append();
    for (const auto& column : to.layout.columns) {
        const auto id = column.type.id;
        const void* source =
            id == type.id ? value : old.table->address(old.row, *old.table->layout.find(id));
        std::memcpy(to.address(row, column), source, column.type.size);
    }
    erase(old);
    locations_[e.index] = {&to, row};
}

void World::discard(std::size_t checkpoint, std::size_t bytes) {
    for (std::size_t i = checkpoint; i < pending_.size(); ++i) {
        const auto& command = pending_[i];
        if (command.kind == Command::Spawn && !alive(command.entity))
            (void)pool_.destroy(command.entity);
    }
    pending_.resize(checkpoint);
    payload_.resize(bytes);
}

void World::flush() {
    try {
        for (const auto& cmd : pending_) {
            switch (cmd.kind) {
                case Command::Spawn: {
                    auto [table, row] = place(cmd.entity, *cmd.layout);
                    auto offset       = cmd.offset;
                    for (const auto& column : cmd.layout->columns) {
                        if (column.type.id == ComponentId::entity) continue;
                        std::memcpy(table->address(row, column), payload_.data() + offset,
                                    column.type.size);
                        offset += column.type.size;
                    }
                    break;
                }
                case Command::Set:
                    change(cmd.entity, cmd.type, payload_.data() + cmd.offset);
                    break;
                case Command::Remove: change(cmd.entity, cmd.type, nullptr); break;
                case Command::Destroy: destroy(cmd.entity); break;
            }
        }
    } catch (...) {
        discard(0, 0);
        throw;
    }
    pending_.clear();
    payload_.clear();
}
}  // namespace engine
