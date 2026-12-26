# Headless collision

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
- `slide` tries X first, then Z from the resulting position. A blocked axis stays unchanged. Each move takes effect immediately. Split longer motion into steps of at most one body width per axis. Larger deltas and missing centers throw `std::invalid_argument`.
- Each cell is one body width. A move checks the static rectangles and at most nine neighboring cells per axis. Storage grows with arena area, including empty space.

[Siege](../../games/siege/world.cpp) rotates movement priority by player ID. The [sawmill](../../apps/headless/sawmill.cpp) advances the front of the queue first. Both decide order independently of ECS storage. The [collision test](../../tests/collision.cpp) compares 20,000 seeded moves with a reference that scans every body.
