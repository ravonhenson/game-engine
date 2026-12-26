#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "engine/entity.h"

// Two typed experiments for the same fixed population. All handles are live,
// and every entity has position and velocity. Only the effect is optional.
namespace bench {
using engine::Entity;
struct Vec {
    int x, z;
    bool operator==(const Vec&) const = default;
};
struct State {
    Vec position, velocity;
    std::uint32_t effect;  // Tick applied, zero when absent.
    bool operator==(const State&) const = default;
};

inline void integrate(Vec& position, Vec velocity) {
    position.x += velocity.x;
    position.z += velocity.z;
}

template <typename T>
struct SparseSet {
    std::vector<std::uint32_t> rows;
    std::vector<Entity> owners;
    std::vector<T> values;

    SparseSet(unsigned count, unsigned capacity) : rows(count, UINT32_MAX) {
        owners.reserve(capacity);
        values.reserve(capacity);
    }
    void add(Entity e, T value) {
        rows[e.index] = static_cast<std::uint32_t>(values.size());
        owners.push_back(e);
        values.push_back(value);
    }
    void remove(Entity e) {
        const auto row          = rows[e.index];
        owners[row]             = owners.back();
        values[row]             = values.back();
        rows[owners[row].index] = row;
        rows[e.index]           = UINT32_MAX;
        owners.pop_back();
        values.pop_back();
    }
    bool has(Entity e) const { return rows[e.index] != UINT32_MAX; }
    T& get(Entity e) { return values[rows[e.index]]; }
    std::size_t bytes() const {
        return rows.capacity() * sizeof(std::uint32_t) + owners.capacity() * sizeof(Entity) +
               values.capacity() * sizeof(T);
    }
};

class Sparse {
    SparseSet<Vec> positions, velocities;
    SparseSet<std::uint32_t> effects;

public:
    Sparse(unsigned count, unsigned marked)
        : positions(count, count), velocities(count, count), effects(count, marked + 1) {}
    void add(Entity e, State s) {
        positions.add(e, s.position);
        velocities.add(e, s.velocity);
        if (s.effect) effects.add(e, s.effect);
    }
    State read(Entity e) {
        return {positions.get(e), velocities.get(e), effects.has(e) ? effects.get(e) : 0};
    }
    void toggle(Entity e, std::uint32_t tick) {
        if (effects.has(e))
            effects.remove(e);
        else
            effects.add(e, tick);
    }
    void set_velocity(Entity e, Vec v) { velocities.get(e) = v; }
    void gather(std::span<const Vec> input) {
        for (std::size_t i = 0; i < velocities.values.size(); ++i)
            velocities.values[i] = input[velocities.owners[i].index];
    }
    void move() {
        for (std::size_t i = 0; i < velocities.values.size(); ++i)
            integrate(positions.get(velocities.owners[i]), velocities.values[i]);
    }
    std::size_t bytes() const { return positions.bytes() + velocities.bytes() + effects.bytes(); }
};

// Each archetype has one or more 16 KiB chunks of parallel component columns.
template <bool WithEffect>
class Table {
    static constexpr unsigned capacity =
        16384 / (sizeof(Entity) + 2 * sizeof(Vec) + (WithEffect ? sizeof(std::uint32_t) : 0));
    struct alignas(64) Chunk {
        std::array<Entity, capacity> owners;
        std::array<Vec, capacity> positions, velocities;
        std::array<std::uint32_t, WithEffect ? capacity : 0> effects;
    };
    static_assert(sizeof(Chunk) == 16384);
    std::vector<Chunk> chunks;
    unsigned size = 0;

    void write(unsigned row, Entity e, State s) {
        auto& c         = chunks[row / capacity];
        const auto i    = row % capacity;
        c.owners[i]     = e;
        c.positions[i]  = s.position;
        c.velocities[i] = s.velocity;
        if constexpr (WithEffect) c.effects[i] = s.effect;
    }

public:
    explicit Table(unsigned maximum) : chunks((maximum + capacity - 1) / capacity) {}
    unsigned add(Entity e, State s) {
        write(size, e, s);
        return size++;
    }
    State read(unsigned row) const {
        const auto& c = chunks[row / capacity];
        const auto i  = row % capacity;
        return {c.positions[i], c.velocities[i], WithEffect ? c.effects[i] : 0};
    }
    Entity remove(unsigned row) {
        const unsigned last = --size;
        const auto moved    = chunks[last / capacity].owners[last % capacity];
        write(row, moved, read(last));
        return moved;
    }
    void set_velocity(unsigned row, Vec v) {
        chunks[row / capacity].velocities[row % capacity] = v;
    }
    template <typename Function>
    void each_chunk(Function visit) {
        unsigned remaining = size;
        for (auto& c : chunks) {
            const unsigned n = std::min(capacity, remaining);
            visit(c, n);
            remaining -= n;
        }
    }
    void gather(std::span<const Vec> input) {
        each_chunk([input](Chunk& c, unsigned n) {
            for (unsigned i = 0; i < n; ++i)
                c.velocities[i] = input[c.owners[i].index];
        });
    }
    void move() {
        each_chunk([](Chunk& c, unsigned n) {
            for (unsigned i = 0; i < n; ++i)
                integrate(c.positions[i], c.velocities[i]);
        });
    }
    std::size_t bytes() const { return chunks.capacity() * sizeof(Chunk); }
};

class Archetypes {
    struct Location {
        unsigned row;
        bool marked;
    };
    std::vector<Location> locations;
    Table<false> plain;
    Table<true> marked;

public:
    Archetypes(unsigned count, unsigned initial)
        : locations(count),
          plain(count - initial + (initial ? 1 : 0)),
          marked(initial ? initial + 1 : 0) {}
    void add(Entity e, State s) {
        if (s.effect)
            locations[e.index] = {marked.add(e, s), true};
        else
            locations[e.index] = {plain.add(e, s), false};
    }
    State read(Entity e) const {
        const auto loc = locations[e.index];
        return loc.marked ? marked.read(loc.row) : plain.read(loc.row);
    }
    void toggle(Entity e, std::uint32_t tick) {
        const auto old = locations[e.index];
        auto state     = read(e);
        // Repair the swapped entity's location before assigning e's new one.
        const Entity moved     = old.marked ? marked.remove(old.row) : plain.remove(old.row);
        locations[moved.index] = old;
        state.effect           = old.marked ? 0 : tick;
        add(e, state);
    }
    void set_velocity(Entity e, Vec v) {
        const auto loc = locations[e.index];
        if (loc.marked)
            marked.set_velocity(loc.row, v);
        else
            plain.set_velocity(loc.row, v);
    }
    void gather(std::span<const Vec> input) {
        plain.gather(input);
        marked.gather(input);
    }
    void move() {
        plain.move();
        marked.move();
    }
    std::size_t bytes() const {
        return locations.capacity() * sizeof(Location) + plain.bytes() + marked.bytes();
    }
};
}  // namespace bench
