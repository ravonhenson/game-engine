#include "siege/world.h"

int main() {
    siege::World world(2);
    const siege::Movement approach[] = {{1, 2}, {-1, -2}};
    if (!world.step(approach)) return 1;
    const auto first = world.snapshot();
    if (first != siege::Snapshot{1, {{1, 2}, {-1, -2}}}) return 2;

    if (world.step({approach, 1}) || world.snapshot() != first) return 3;
    if (!world.step(approach)) return 4;
    if (world.snapshot() != siege::Snapshot{2, {{2, 4}, {-2, -4}}}) return 5;
    if (first != siege::Snapshot{1, {{1, 2}, {-1, -2}}}) return 6;

    siege::World replay(2);
    if (!replay.step(approach) || !replay.step(approach)) return 7;
    return replay.snapshot() == world.snapshot() ? 0 : 8;
}
