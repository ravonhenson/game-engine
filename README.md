# Multiplayer game engine

A C++20 game engine built around two things: **battles with over a thousand players** and **real-time rendering**.

![Two armies meeting at Cinder Gate at dusk](research/results/cinder-gate/breach.png)

[Watch the 30-second film](research/results/cinder-gate/cinder-gate.mp4)

## Overview

Use the engine to build a game in its [scene editor](docs/EDITOR.md) with your own C++ components. The same game code can run in a window or on a server.

It includes an ECS, physics, animation, terrain and [whole planets](docs/ARCHITECTURE.md#planets). **Siege**, a castle battle, is the example game that pushes the multiplayer and renderer hardest.

## Setup

You need CMake 3.24+, a C++20 compiler and, for graphics, the [Vulkan SDK](https://vulkan.lunarg.com/).

### Windows graphics build

Run from a Visual Studio x64 developer PowerShell with Ninja installed.

```powershell
cmake -S . -B build/win -G Ninja -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=ON
cmake --build build/win
.\build\win\editor.exe
```

### macOS graphics build

Install the Xcode command line tools. The Vulkan SDK must include MoltenVK.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=ON
cmake --build build -j
./build/editor
```

### Headless build

For servers and tests. This is the only build available on Linux, and it doesn't need Vulkan.

```sh
cmake -S . -B build/headless -DENGINE_BUILD_GRAPHICS=OFF
cmake --build build/headless -j
ctest --test-dir build/headless --output-on-failure
```

Add `-DBUILD_SIEGE=OFF -DBUILD_ISLAND=OFF -DBUILD_IMPACT=OFF` to build the engine without its example games.

The [demo guide](docs/DEMOS.md) lists what to run next. Start with `battlefield --play` for a 30-second castle battle.

## Multiplayer

**One server kept 1,296 simulated players in sync at 60 updates per second.** Every player received every other player's movement on every tick, and the setup passed all three five-minute trials on EC2. [See the results](research/CAPACITY.md)

- **Server authority:** the server decides what happens, and clients predict their own movement to stay responsive.
- **Packet loss recovery:** missing updates are detected and sent again.
- **Smaller updates:** delta snapshots cut the data sent by 45% in a 1,440-player test. [Comparison](research/FANOUT.md)
- **Repeatable tests:** battles can be recorded, replayed and checked tick by tick.

These trials measured movement, without combat. The UDP server and client run on macOS and Linux.

Read [how the protocol works](research/NETWORKING.md).

## Rendering

The Vulkan renderer handles dense crowds and large scenes with many lights.

- **Global illumination:** light bounces between surfaces and responds as the scene changes.
- **Reflections:** ray-traced reflections of the scene, on GPUs with ray query support.
- **Many lights:** clustered lighting, with shadows for point lights and spotlights.
- **GPU-driven geometry:** the GPU skips objects the camera can't see.
- **Temporal anti-aliasing:** smooth edges in motion, with optional lower-resolution rendering.
- **Reference path tracer:** an offline renderer for checking real-time lighting against an accurate result.

Read the [renderer guide](engine/renderer/README.md) or see the [benchmarks](docs/RENDER_BENCHMARKS.md).

## More

[Architecture](docs/ARCHITECTURE.md) · [Assets](docs/ASSETS.md) · [Packaging a game](docs/PACKAGING.md) · [Roadmap](ROADMAP.md) · [Licenses](third_party/README.md)
