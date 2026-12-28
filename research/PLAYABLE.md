# Cinder Gate

[Watch the 30-second film](results/cinder-gate/cinder-gate.mp4) · [Inspect the UDP trial results](FANOUT.md#short-run-boundary) · [See the engine architecture](../docs/ARCHITECTURE.md)

**Can one server keep everyone updated when the armies meet?** At 1,632 simulated clients, all three short EC2 trials passed. At 1,728, one trial missed 41 acknowledgments. At 1,920, every trial failed strict delivery even though the worst dispatch p99 was 23.210 ms. The server can finish its first send pass under 25 ms while clients fall behind.

The film shows a **local** 256-fighter match. At 15 seconds it overlays the **archived** EC2 movement study. Melee and video capture were outside that workload. The [sustained link measurements](FANOUT.md#sustained-outbound-bandwidth) also rule out treating the short sweep as sustained capacity.

## Play on macOS

Use the [graphics prerequisites](../README.md#macos-graphics-build) and Python 3.9+ for the launcher. Run from the repository root.

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=ON -DENGINE_BUILD_TOOLS=ON
cmake --build build/release --parallel 8
./build/release/battlefield --play
```

![The Coral captain holding the gate against Lagoon](results/cinder-gate/captain.png)

You control the Coral captain under the **YOU** marker. Move toward the opening and hold Space when opponents come within 1.4 m. Every knockdown gives your side one point. The higher score at 30 seconds wins. Equal scores draw.

| Key | Action |
| --- | --- |
| WASD | Move the captain. W goes toward the keep. |
| Space | Strike the nearest eligible opponent. Hold to repeat. |
| F | Switch to free flight. A bot takes over until you return. |
| WASD, Q/E, drag, Shift | Fly, descend or ascend, aim and accelerate in spectator mode. |
| P, H, R, Escape | Pause, hide the HUD, restart or exit. |

Use `--players 2` for a duel or any even count through 512. The local limit bounds the nearest-opponent scan. The default replay, headless server and network roster limit are unchanged. Builds without tools can play and fly but omit the score, player marker and study panel.

## How a round works

```mermaid
flowchart LR
    Keys[Controls or scripted orders] --> Match[Siege Match at 60 Hz]
    Bots[Formation steering] --> Match
    Match --> World[World movement and collision]
    World --> Hits[Target selection and damage]
    Hits --> Round[Immutable round]
    Round --> Pose[Interpolate positions and select joint poses]
    Round --> HUD[Score and captain status]
    Pose --> Vulkan[Shadow atlas and dusk renderer]
    HUD --> Vulkan
```

[Match](../games/siege/match.cpp) owns formation, attack timing, health and score. A tick first moves all fighters through the existing integer collision grid. Ready attackers lock targets before damage is applied. Two opponents can knock each other down in one tick. Multiple attackers hitting the same opponent earn a single point. Stable player order breaks distance ties.

Captains have six health and deal two damage. Other fighters have three health and deal one. A hit starts a 36-tick cooldown. A fallen fighter keeps its collision square, gets up after two seconds and has half a second of protection. The [viewer](../apps/battlefield/play.cpp) holds two published rounds. Its [action poses](../apps/battlefield/playback.cpp), sparks and dust have no effect on scoring. The [headless test](../tests/match.cpp) checks input taps, simultaneous strikes, recovery, stable snapshots and deterministic replay of a complete round.

## Reproduce the film and chart

```sh
python3 -B tools/cinder_demo.py --build build/release
python3 -B tools/cinder_demo.py --table
python3 -B tools/cinder_demo.py --build build/release --movie build/release/cinder-gate.mp4
./build/release/battlefield --play --capture build/release/captain.png --tick 52
```

The [launcher](../tools/cinder_demo.py) reads the [middle](results/ec2-fanout/middle-series-6.jsonl.gz) and [scaling](results/ec2-fanout/scaling-series-6.jsonl.gz) series. It skips 60 warm-up ticks, recomputes the nearest-rank p99 from 600 dispatch samples per run and checks it against the recorded percentile. The table prints client count, worst p99 in microseconds, strict passes and total missing ACKs. For each size the chart uses the largest of three per-run p99 values. A pass also requires correct inputs, updates and timely acknowledgments under the [measurement contract](../ROADMAP.md#measurement-contract).

The graphics build uses the same timed camera path for playback and export. The [macOS encoder](../tools/cinder_movie.swift) needs Swift and AVFoundation. It writes a new silent H.264 MP4 at 1280×720 and 30 fps. The launcher uses a temporary directory for 900 PNGs and refuses an existing movie path. The capture advances two ticks per frame, independent of desktop refresh. To see the game without the chart, use `./build/release/battlefield --play --demo`.

### GPU comparison

One 30-second run per mode on an Apple M5 with MoltenVK 1.4.2, Release, 1600×900 drawable, 256 fighters, HUD and chart enabled. The initial presentation precedes the session clock. The measurements use completed GPU timestamps during interactive playback. No PNG readback or encoding took place in either run.

| Shadow mode | Samples | GPU p50 | GPU p99 | Dropped simulation ticks |
| --- | ---: | ---: | ---: | ---: |
| Single, `--single-shadow` | 3,598 | 4.700 ms | 5.545 ms | 0 |
| Three cascades | 3,601 | 4.842 ms | 5.721 ms | 0 |

Repeat the first launcher command with and without `--single-shadow`. Leave the window size unchanged and let the clock run out. A single pair establishes a budget check only. The [three cascades](../engine/renderer/README.md#directional-shadows) share one depth image and improve detail near the fighters at the cost of coarser distant shadows and more caster draws. Only the playable mode opts in. The [replay benchmarks](BATTLEFIELD.md) retain their original single map.

## Inspect live network performance

```sh
python3 -B tools/live_battlefield.py --build build/release --players 64 --player 12 --ticks 180 \
  --server-trace build/release/ticks.csv --metrics build/release/windows.csv \
  --frame-trace build/release/frames.csv --time 2.3 --capture build/release/live.png
```

```mermaid
flowchart LR
    Clients[UDP clients] -->|Inputs and ACKs| Server[Authoritative movement world]
    Server -->|Full roster per tick| Clients
    Clients --> Feed[Verified state and local prediction]
    Feed --> View[Battlefield live]
    Server -->|Optional local CSV every 60 ticks| View
    GPU[Completed frame counters] --> View
```

The [loopback capture](results/cinder-gate/loopback/live-proof.png) shows player 12 at confirmed tick 139. The right panel covers ticks 61–120. The server writes only complete windows after fanout and repairs. The viewer matches the session and roster and reads only complete rows. This diagnostic file adds local I/O, so normal benchmark runs leave it disabled.

| Display | Where to check it |
| --- | --- |
| Dispatch p50 and p99 | Sort `dispatched_us - cutoff_us` from [ticks.csv](results/cinder-gate/loopback/ticks.csv) for the indicated 60 ticks. Ranks 30 and 60 give 2.205 and 3.289 ms in this example. The bar fills at 25 ms. |
| Past next tick | Count dispatches finishing at or after the next scheduled cutoff. The cadence is 60 Hz, about 16.67 ms. This window had zero. |
| Payload | [windows.csv](results/cinder-gate/loopback/windows.csv) gives 2,096,640 snapshot bytes including repairs over 999,998 µs. Multiply by eight and divide by elapsed microseconds for 16.77 Mbit/s. Excludes headers, client inputs and ACKs. |
| Roster, visible and GPU | The server roster has 64 players. The [frame record](results/cinder-gate/loopback/frames.csv) at `time_us=373210376063` has 63 visible and 3.09512 ms GPU time. These are completed frame counters. Missing counters display as dashes. |
| NET and ERR | NET uses `verified_us - cutoff_us` for the watched client. ERR flashes the latest nonzero correction for 300 ms. Look back through `last_error_mm` and `verified_us` for that correction. |

Use `--ticks 3600` for a minute of interaction. Arrow keys steer the watched player in this mode. Press H to toggle the diagnostics. The [integration test](../tests/live_view.py) compares the panel to the server trace and checks convergence under loss.

## Linux headless workflow

With CMake 3.24+, C++20 and Python 3.9+, run the match test, UDP study and archived percentile check without a window or Vulkan.

```sh
cmake -S . -B build/cpu -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=OFF
cmake --build build/cpu --parallel 8
ctest --test-dir build/cpu --output-on-failure
python3 -B tools/network_study.py --build build/cpu --players 8 --ticks 120 --drop-every 7
python3 -B tools/cinder_demo.py --table
```

The [Linux CI configuration](../.github/workflows/ci.yml) also covers sanitizer and standalone builds. The current graphics target uses macOS windowing.

## Native Windows Vulkan assessment

The reusable pieces are the simulation, scene data, GLSL, draw submission and Vulkan passes. A Windows port still needs work in three places.

1. Add a Win32 implementation of the [platform interface](../engine/platform/include) for the window, input, focus, DPI, image I/O and Vulkan surface. Select it in [CMake](../engine/CMakeLists.txt) and replace the current top-level Apple-only graphics check.
2. Make portability enumeration conditional in [Vulkan context setup](../engine/renderer/vulkan/context.cpp). Exercise swapchain resize, lost focus, shadow captures and timestamp support on a native driver. Port the Objective-C++ graphics tests or provide equivalent native tests.
3. Provide a Windows socket backend for the [POSIX UDP transport](../networking/udp.cpp), plus equivalents for process timing and resource counters. Re-run loss, repair and deadline tests before comparing capacity across platforms. The Swift movie exporter can remain a macOS packaging tool.
