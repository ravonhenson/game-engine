#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>

namespace engine {
// One authoritative timeline, owned by the simulation thread. Lookups borrow
// their value until that slot is reused, the history is cleared or it is destroyed.
template <class State, std::size_t Capacity>
class TickHistory {
    static_assert(Capacity > 0);
    // Once a full slot is evicted, installing the replacement must succeed.
    static_assert(std::is_nothrow_move_constructible_v<State>);

public:
    [[nodiscard]] std::size_t size() const { return size_; }
    [[nodiscard]] static constexpr std::size_t capacity() { return Capacity; }

    // The first tick may be arbitrary. Reject gaps, duplicates and tick wrap
    // without evicting any history. Start a new timeline with clear().
    [[nodiscard]] bool store(std::uint64_t tick, State state) {
        if (size_ && (tick <= newest_ || tick - newest_ != 1)) return false;
        slots_[tick % Capacity].emplace(tick, std::move(state));
        newest_ = tick;
        if (size_ < Capacity) ++size_;
        return true;
    }

    [[nodiscard]] const State* find(std::uint64_t tick) const {
        const auto& slot = slots_[tick % Capacity];
        return slot && slot->tick == tick ? &slot->state : nullptr;
    }

    [[nodiscard]] const State* latest() const { return size_ ? find(newest_) : nullptr; }

    void clear() {
        for (auto& slot : slots_)
            slot.reset();
        size_ = 0;
    }

private:
    struct Entry {
        std::uint64_t tick;
        State state;
    };
    std::array<std::optional<Entry>, Capacity> slots_;
    std::uint64_t newest_ = 0;
    std::size_t size_     = 0;
};
}  // namespace engine
