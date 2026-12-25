# Castle siege engine

A C++20 prototype for real-time rendering and dense multiplayer research. The [ten-milestone roadmap](ROADMAP.md) defines the full-relevance workload and the P99 latency goal.

## Headless build

Requires CMake 3.24+ and a C++20 compiler. This configuration skips Vulkan discovery, shader compilation, Objective-C++, windowing and the sandbox apps.

```sh
cmake -S . -B build/headless -DSIEGE_BUILD_GRAPHICS=OFF
cmake --build build/headless -j
ctest --test-dir build/headless --output-on-failure
```

The simulation smoke test advances two players, checks that a partial input batch leaves the world unchanged, and replays the inputs. This is an early build and ownership test. Server networking and performance benchmarks come later.

## macOS graphics build

A C++20 renderer for macOS using Vulkan 1.3 through MoltenVK. Install CMake 3.24+, Xcode command line tools and the Vulkan SDK with glslc, MoltenVK and the Khronos validation layer.

```sh
cmake -S . -B build -DSIEGE_BUILD_GRAPHICS=ON
cmake --build build -j
./build/playground
```

The playground opens a resizable observatory. Move with WASD, hold Shift for speed, drag the left mouse button to look around, and use Q/E to descend or ascend. Escape exits. The camera can fly through objects.

Run `./build/triangle` for the minimal example. Run `ctest --test-dir build --output-on-failure` with a desktop session and Metal access to exercise both rendering paths, two window resizes and resource cleanup.

## Profiling

See the [playground benchmark](research/PROFILING.md) for repeatable CPU and GPU measurements, allocation coverage and JSON export.

## Building a scene

Start in [apps/sandbox/playground.cpp](apps/sandbox/playground.cpp). The [public API](engine/renderer/include/engine/engine.h) owns the window and GPU resources. Load assets once, then pass a camera, a span of draw items and an optional point light to `render` each frame. Coordinates use Y up and a default view down negative Z. Rotations are in radians.

- Mesh loading reads the first mesh in a local glTF or GLB using [cgltf 1.15](third_party/cgltf.h) (MIT). Supply triangle primitives with positions, normals and UV0. The caller supplies materials and transforms. Keep external buffers alongside their glTF files.
- Textures are opaque sRGB images. Handles start at one, with zero indicating loading failure. They live until the engine closes. The descriptor pool supports 128 textures.
- Uploads are synchronous and rendering uses one frame in flight. Rebuild after moving the project because shader and asset paths are set by CMake.


## Dependency boundaries

- [siege_simulation](simulation/include/siege/world.h) owns world state. Callers supply tick inputs and receive independent snapshots. Only the C++ standard library is required. Future server and client targets can share this library.
- The playground uses the public `engine` target, which exposes input and rendering types. The renderer privately uses `engine_assets` for glTF, `engine_platform` for macOS services and Vulkan for drawing. The low-level triangle and graphics test opt into `engine_vulkan`.
- Future apps will convert simulation snapshots to draw items. Keep timing, OS input, graphics handles and transport outside the simulation. Add modules when the roadmap gives them work to do.
