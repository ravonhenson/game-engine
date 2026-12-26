# Component storage study

**Decision.** Use [chunked archetypes](../engine/ecs/README.md) as the engine's default component storage. Process independent updates in storage order. Keep frequently changing values such as stamina in existing components. Revisit sparse storage for optional effects if adding and removing them becomes a measured bottleneck.

The timing depends on the input path. With 8,192 agents and a fixed set of components, both layouts took 7.63 µs when the application wrote velocities one entity at a time. When each layout walked its own rows and read from a dense input array, archetypes took 3.44 µs and sparse sets took 6.54 µs. That saved about 3.1 µs per pass on this machine. Collision resolution, rendering and network replication are outside this measurement.

## Results

The table shows microseconds for one pass over **all 8,192 agents** in storage order. Each cell is the median of eight trial percentiles. A toggle adds or removes a four-byte effect component on one entity.

| Effects present | Toggles per tick | Sparse P50 | Archetype P50 | Sparse P99 | Archetype P99 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 0 | 6.54 | 3.44 | 9.42 | 4.38 |
| 4,096 | 0 | 6.56 | 4.12 | 9.15 | 5.31 |
| 4,096 | 8 | 6.60 | 5.04 | 9.81 | 6.67 |
| 4,096 | 82 | 6.81 | 5.48 | 8.88 | 7.21 |
| 4,096 | 820 | 9.02 | 8.94 | 13.50 | 12.35 |
| 4,096 | 4,096 | 17.27 | 24.69 | 23.23 | 32.06 |

At 820 changes per tick the P50 ranges overlap across trials. At 4,096 changes, sparse sets spent 10.85 µs on membership changes compared with 19.40 µs for archetypes. The sparse implementation changes only the effect set. The archetype implementation also moves the entity's existing data and updates the row map.

The [trial CSV](results/ecs-m45.csv) includes both input orders, stage medians and reserved storage. For the stable 8,192-agent case the prototypes reserved about 272 KiB for archetypes and 352 KiB for sparse sets. At 256 agents a partially filled chunk brings archetypes to 18 KiB versus 11 KiB for sparse sets. These figures include allocated columns and indexes and exclude the shared entity pool, input traces, allocator overhead and container objects.

## Reproduce

Recorded on an Apple M5 with 16 GiB RAM, macOS 26.6, AppleClang 21.0.0, CMake 4.4.4 and Release flags `-O3 -DNDEBUG`. The runner uses a single thread. Run without other heavy workloads.

```sh
cmake -S . -B build/ecs -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/ecs --target ecs_bench --parallel
ctest --test-dir build/ecs -R '^ecs_storage$' --output-on-failure
./build/ecs/ecs_bench > build/ecs/trials.csv
python3 tools/summarize_ecs.py build/ecs/trials.csv
```

The timing table covers the original two prototypes. Run `./build/ecs/ecs_bench --verify` for a separate correctness check that includes [engine::World](../engine/ecs/include/engine/world.h). It compares position, velocity and effect membership and values every tick under both input orders. CTest runs a smaller version with partial chunks and full effect turnover.

## What the runner tests

1. The [runner](../apps/benchmark/ecs.cpp) generates the two [milestone 4 workloads](SIMULATION.md) using 256 agents for 1,200 ticks with seed 37 and 8,192 agents for 720 ticks with seed 2026. It records actual displacement after collision resolution as the velocity input for each tick.
2. The [two layouts](../apps/benchmark/layouts.h) each store a position and velocity per entity. Sparse sets pack each component independently and map entity slots to rows. Archetypes use 16 KiB chunks with parallel columns, grouped by whether the entity has an effect. These are typed benchmark implementations. Siege still uses its existing world.
3. The synthetic effects workload pairs marked and unmarked entities. Each tick a seeded selection of pairs swaps effect membership. The total marked count stays constant. Every run uses the same fixed population with live, consecutive slots.
4. A timed sample includes effect changes, velocity writes and position integration. In **scatter** mode the application walks handles and looks up a destination for each write. In **gather** mode each layout walks its own velocity rows and reads input by owner index. Both assume a complete input array is available. Packing incoming network messages into that array would be additional work.
5. Before timing, the runner checks every entity's position, velocity and effect stamp after every tick against the recorded positions and a separate effect array. Timed trials check final state after sampling. The CSV checksum identifies the source world. The tests also exercise chunk boundaries, partially full chunks and complete effect turnover.
6. Each pair of layouts runs eight times in alternating order. The first 60 ticks of each trial warm the data, leaving 1,140 or 660 measured ticks. Percentiles use nearest rank within each trial. The timer includes intermediate clock reads. Small cases approach clock resolution.

This study covers two small component combinations. More combinations, sparse input delivery, wider components, entity creation and destruction, and the order required by the collision solver can change the result. Preserve Siege's deterministic collision priority when integrating a storage layout.
