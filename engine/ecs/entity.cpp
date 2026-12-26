#include "engine/entity.h"

#include <stdexcept>

namespace engine {
Entity EntityPool::create() {
    if (free_head_ == end) {
        if (slots_.size() == end) throw std::length_error("entity index space exhausted");
        auto index = static_cast<std::uint32_t>(slots_.size());
        slots_.emplace_back();
        return {index, slots_.back().generation};
    }
    auto index = free_head_;
    auto& slot = slots_[index];
    free_head_ = slot.next;
    slot.next  = occupied;
    return {index, slot.generation};
}

bool EntityPool::alive(Entity entity) const noexcept {
    if (entity.index >= slots_.size()) return false;
    const auto& slot = slots_[entity.index];
    return slot.next == occupied && slot.generation == entity.generation;
}

bool EntityPool::destroy(Entity entity) noexcept {
    if (!alive(entity)) return false;
    auto& slot = slots_[entity.index];
    if (slot.generation == UINT32_MAX) {
        // Retire the slot permanently so wraparound can never revive an old handle.
        slot.next = end;
    } else {
        ++slot.generation;
        slot.next  = free_head_;
        free_head_ = entity.index;
    }
    return true;
}
}  // namespace engine
