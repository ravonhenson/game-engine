# Breach simulation and replay

## Reproduce on Linux or macOS

Use a C++20 compiler and CMake 3.24 or newer. The runner works without graphics libraries or a window server.

```sh
cmake -S . -B build/headless -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/headless -j
ctest --test-dir build/headless --output-on-failure
./build/headless/breach --players 256 --ticks 1200 --seed 37 --record build/breach.trace
./build/headless/breach --replay build/breach.trace
```

Both commands should end with `checksum=16507109696710103478`. Add `--paced` for 20 seconds of wall-clock playback. The runner uses absolute deadlines and executes overdue ticks without skipping them. Omit the recording option to run entirely in memory.

## What happens in a tick

- [Breach agents](../games/siege/include/siege/breach.h) start in opposing ranks. Every 15 ticks they choose new targets in two lanes through an 8 m opening. They reverse every six seconds. A seeded MT19937 generator supplies the target offsets.
- [Siege](../games/siege/world.cpp) stores players in an [ECS world](../engine/ecs/README.md) grouped by team. Player IDs alternate teams. Siege validates the input batch, gathers proposed moves in storage order and resolves them in rotating player-ID order. It updates the dense player view alongside the grid. Movement is 50 mm per tick on a single axis or 35 mm per axis diagonally at 60 Hz.
- Siege supplies a 128 m square arena, two wall rectangles and a 500 mm square footprint per player. The [engine collision grid](../engine/simulation/README.md) checks at most nine cells per attempted axis. It tries X then Z, allowing sliding and blocking overlaps with other players, the wall and arena edges. Crowds can jam. The grid has no role in network relevance.
- The [world API](../games/siege/include/siege/world.h) exposes a borrowed view for agents and an immutable, owned snapshot for render consumers. IDs start at one and remain fixed for the run. The 8,192-player limit comes from the initial spawn layout. There is no join or leave protocol yet.

## Trace format

The text header is `BREACH1 players ticks seed`. Each following line contains a movement string, one-based tick number and decimal post-tick checksum. Each player contributes one digit in ID order, computed as `(dx + 1) + 3 * (dz + 1)`. Replay reads the inputs directly, so the seed is metadata. The checksum is FNV-1a over the little-endian 64-bit tick followed by each player's 32-bit ID, X and Z in order. It detects state divergence. Different inputs that result in identical positions can yield the same checksum.

The runner exits unsuccessfully on missing or extra ticks, invalid movement codes or mismatched state. Change the format version and regression fixture when simulation rules change incompatibly.

## Verification

| Release environment | Compiler | CMake | Result |
| --- | --- | --- | --- |
| macOS 26.6 arm64, Apple M5 | AppleClang 21.0.0 | 4.4.4 | All 1,200 Linux ticks verified |
| Ubuntu 24.04 arm64 container under Colima | GCC 13.3.0 | 3.28.3 | All 1,200 macOS ticks verified |

Independent recordings of the commands above were byte-identical. Both files had SHA-256 `7dde44202948033f7314eff4ee8c8bb4d94f275e2b0d20ee2eb0a8832a7f9115`. The automated tests also compare paced and unpaced recordings, check rejection of malformed traces and check crowd collisions against every pair.

Both the ECS integration and the extraction of the collision grid reproduced the pre-ECS traces for 256 agents and 8,192 agents on macOS and Linux. The larger run used 720 ticks and seed 2026 and ended at checksum `2890438845040811698`. A [regression test](../tests/replay.cmake) also checks 2,049 agents with uneven team sizes across multiple chunks. All runs used in-process agents. The study covers deterministic simulation only. Rendering, transport, full-relevance publication and the P99 latency target remain separate measurements.
