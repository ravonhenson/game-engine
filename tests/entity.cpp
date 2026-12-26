#include "engine/entity.h"

#include <vector>

int main() {
    engine::EntityPool pool;
    if (pool.alive({}) || pool.destroy({UINT32_MAX, 1})) return 1;

    const auto original = pool.create();
    if (!pool.alive(original) || pool.alive({})) return 2;
    if (!pool.destroy(original) || pool.destroy(original) || pool.alive(original)) return 3;
    if (pool.alive({original.index, original.generation + 1})) return 4;

    const auto replacement = pool.create();
    if (replacement.index != original.index || replacement == original) return 5;
    if (pool.alive(original) || pool.destroy(original) || !pool.alive(replacement)) return 6;

    // Grow the pool, recycle alternating slots, and check both generations.
    std::vector<engine::Entity> entities;
    for (int i = 0; i < 8192; ++i)
        entities.push_back(pool.create());
    std::vector<bool> vacant(entities.size() + 1);
    for (std::size_t i = 0; i < entities.size(); i += 2) {
        if (!pool.destroy(entities[i])) return 7;
        vacant.at(entities[i].index) = true;
    }
    for (std::size_t i = 0; i < entities.size(); i += 2) {
        const auto next = pool.create();
        if (!vacant.at(next.index) || !pool.alive(next)) return 8;
        vacant[next.index] = false;
    }
    for (std::size_t i = 0; i < entities.size(); ++i)
        if (pool.alive(entities[i]) != (i % 2 != 0)) return 9;
    return pool.alive(replacement) ? 0 : 10;
}
