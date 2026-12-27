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

- [Breach agents](../games/siege/include/siege/breach.h) start in opposing ranks. Every 15 ticks they choose new targets in two lanes through an 8 m opening. They reverse every six seconds. Use one seeded generator per run. Repeated reads of `commands(world)` within a 15-tick interval return the same batch without advancing the random sequence.
- [Siege](../games/siege/world.cpp) stores players in an [ECS world](../engine/ecs/README.md) grouped by team. Player IDs alternate teams. Siege validates the input batch, gathers proposed moves in storage order and resolves them in rotating player-ID order. It updates the dense player view alongside the grid. Movement is 50 mm per tick on a single axis or 35 mm per axis diagonally at 60 Hz.
- Siege supplies a 128 m square arena, two wall rectangles and a 500 mm square footprint per player. The [engine collision grid](../engine/simulation/README.md) checks at most nine cells per attempted axis. It tries X then Z, allowing sliding and blocking overlaps with other players, the wall and arena edges. Crowds can jam. The grid has no role in network relevance.

## Snapshot ownership

The simulation thread owns the [world](../games/siege/include/siege/world.h). Use `world.players()` for immediate access on that thread. The span is valid until the next successful step or world destruction.

Call `auto snapshot = world.snapshot()` on the simulation thread to retain a tick. The first call copies the player array once. Further calls for that tick share the same `std::shared_ptr<const siege::Snapshot>`. Read `snapshot->tick` and `snapshot->players`. Rejected inputs leave the published tick intact. Ticks without readers incur no snapshot copy.

Pass the handle through a synchronized queue to another thread. A reader can keep it after the world advances or is destroyed. Bound the queue because each retained 8,192-player tick holds 96 KiB of player data. The [publication test](../tests/publication.cpp) checks lifetime, reuse and deterministic repeated input reads.

## Historical position queries

With `--rewind K`, the [runner](../apps/headless/main.cpp) captures tick zero and every successful tick in one [SnapshotHistory](../games/siege/include/siege/snapshot_history.h) per run. It compares the selected player's X and Z coordinates in millimeters at the final tick and K ticks earlier. `--player` defaults to 1.

```sh
./build/headless/breach --players 64 --ticks 60 --seed 2026 --record build/positions.trace --rewind 6 --player 42
./build/headless/breach --replay build/positions.trace --rewind 6 --player 42
```

Both commands report `past_tick=54 past_mm=(5985,750) current_tick=60 current_mm=(5775,750)`. The lookup leaves the live world and the recorded inputs unchanged.

The [ring](../engine/simulation/README.md#tick-history) holds 32 shared snapshots including the latest tick. At 60 Hz the oldest position is at most 31 ticks (516.7 ms) behind. A full ring at 8,192 players retains 3 MiB of player data. External readers can keep older snapshots alive. Without `--rewind` the runner skips publication.

This is position history for future lag compensation. The server will still need to validate the requested time and apply the game's hit rules. Restoring a simulation would also require any other state that affects the next tick, such as the agents' random generator and cached commands.

## Handoff to networking

- Siege assigns IDs 1 through N for the run. The spawn layout caps N at 8,192. The [UDP server](NETWORKING.md) seals one command per ID in order, uses neutral movement for missing inputs and flags an invalid trial. Mid-match joins and departures remain open.
- The replication layer shares one encoded tick across recipients. Roster order determines IDs. The wire format encodes the tick and integer positions explicitly. ECS handles and in-memory struct layouts stay local. The client accounts for all N(N−1) required recipient updates independently of camera visibility.
- The [live client](NETWORKING.md#live-battlefield) owns buffering and gap handling. Remote interpolation consumes two consecutive ticks with identical rosters. Local prediction reuses Siege's movement and collision rules. The renderer takes scene data and has no dependency on Siege or transport.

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
