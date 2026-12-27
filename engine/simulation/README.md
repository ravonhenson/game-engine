# Headless simulation

## Collision

Link `engine_simulation` and include [engine/collision.h](include/engine/collision.h). A `SquareGrid` tracks equal-sized squares moving among fixed, axis-aligned rectangles on an integer XZ plane. The game supplies the units, bounds, half-size, obstacles and movement order.

```cpp
engine::SquareGrid grid({{0, 0}, {20, 12}}, 2, {{{8, 0}, {9, 6}}});
engine::PointXZ p{6, 2};
if (grid.insert(p)) {
    p = grid.slide(p, {4, 4});  // The wall blocks X. The new center is (6, 6).
    (void)grid.erase(p);
}
```

- `insert` rejects overlaps and bodies extending outside the bounds. Edges may touch.
- Each center identifies one body. Store the center returned by `slide` and use it for the next move or removal. `erase` returns false for an absent center.
- `clear()` removes all bodies while preserving bounds, walls and allocated cells. A client can reuse the grid to validate a new snapshot.
- `slide` tries X first, then Z from the resulting position. A blocked axis stays unchanged. Each move takes effect immediately. Split longer motion into steps of at most one body width per axis. Larger deltas and missing centers throw `std::invalid_argument`.
- Each cell is one body width. A move checks the static rectangles and at most nine neighboring cells per axis. Storage grows with arena area, including empty space.

[Siege](../../games/siege/world.cpp) rotates movement priority by player ID. The [sawmill](../../apps/headless/sawmill.cpp) advances the front of the queue first. Both decide order independently of ECS storage. The [collision test](../../tests/collision.cpp) compares 20,000 seeded moves with a reference that scans every body.

## Tick history

Link `engine_simulation` and include [engine/tick_history.h](include/engine/tick_history.h). `engine::TickHistory<State, Capacity>` keeps one consecutive timeline on the simulation thread. A fixed array of slots holds tick numbers and values. The ring accepts move-only values with a nonthrowing move constructor.

- `store(tick, state)` accepts any first tick and then requires the next consecutive 64-bit tick. A duplicate, gap, older tick or counter wrap returns false and leaves the history intact. Use `clear()` to release the stored values and start over.
- `find(tick)` checks the tick number in the indexed slot. An expired or future tick returns null. `latest()` returns null on an empty history. Both lookups and insertion take constant time for fixed-cost values.
- The returned pointers borrow storage until the slot is reused or the history is cleared or destroyed. To retain shared state, copy its handle while the slot is valid. [Siege](../../games/siege/include/siege/snapshot_history.h) wraps this operation and returns an immutable snapshot handle.
