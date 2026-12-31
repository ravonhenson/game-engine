# Multiplayer game engine

[Watch Cinder Gate in 30 seconds](research/results/cinder-gate/cinder-gate.mp4) · [Play the breach and inspect the network results](research/PLAYABLE.md)

A C++20 engine for real-time rendering and headless simulation. Siege is the first game and the dense multiplayer workload for the [research roadmap](ROADMAP.md). A small sawmill demo exercises the same ECS and collision code with different rules.

See [Engine architecture](docs/ARCHITECTURE.md) for module ownership, the path from a simulation tick to a rendered frame, and how to add another game.

Run `./build/editor` after the [macOS graphics build](#macos-graphics-build). Choose an empty folder for a new game or open an existing project. The [scene editor guide](docs/EDITOR.md) covers live editing, hot reload, Play mode and adding your own C++ components.

Run `./build/world` for the [Island terrain tools](docs/EDITOR.md#try-the-island). Drag a terrain slider, sculpt a hillside, place starting spots and resources, then watch the courier find a route. Edits autosave to `island.world` in the working directory.

## Headless build

Requires CMake 3.24+ and a C++20 compiler. This configuration skips Vulkan discovery, shader compilation, Objective-C++, windowing and the sandbox apps.

```sh
cmake -S . -B build/headless -DENGINE_BUILD_GRAPHICS=OFF
cmake --build build/headless -j
ctest --test-dir build/headless --output-on-failure
```

Run the breach with 256 seeded agents for 20 simulated seconds, then verify every recorded tick.

```sh
./build/headless/breach --players 256 --ticks 1200 --seed 37 --record build/breach.trace
./build/headless/breach --replay build/breach.trace
```

Add `--paced` to either command for real-time playback at 60 Hz. The default runs as fast as possible. See [simulation rules and cross-platform replay results](research/SIMULATION.md).

Use `--rewind` on a simulation or replay to compare a player's final position with one up to 31 ticks earlier. This example inspects player 42 at ticks 54 and 60, 100 ms apart. [Snapshot history](research/SIMULATION.md#historical-position-queries) is opt-in.

```sh
./build/headless/breach --players 64 --ticks 60 --seed 2026 --rewind 6 --player 42
```

Run `./build/headless/sawmill --paced` to watch eight logs queue, get cut and leave as 24 boards. It runs at 8 Hz in the terminal. Omit `--paced` to print only the result.

To check the engine and sawmill independently of Siege, Island and Impact, build them in a separate directory.

```sh
cmake -S . -B build/standalone -DENGINE_BUILD_GRAPHICS=OFF -DBUILD_SIEGE=OFF -DBUILD_ISLAND=OFF -DBUILD_IMPACT=OFF
cmake --build build/standalone -j
ctest --test-dir build/standalone --output-on-failure
```

Both configurations enable CPU animation, 3D physics, terrain and glTF import. Run their tests with `ctest --test-dir build/standalone -R 'animation_test|physics_test|terrain_test|asset_library_test' --output-on-failure`. For a minimal headless build add `-DENGINE_BUILD_ANIMATION=OFF -DENGINE_BUILD_PHYSICS=OFF -DENGINE_BUILD_TERRAIN=OFF -DENGINE_BUILD_ASSETS=OFF` when configuring. Each switch works independently. See the [source revisions and licenses](third_party/README.md).

## UDP networking study

Use the headless build on macOS or Linux and Python 3.9+. Run the same seeded breach with strict recovery and eventual convergence, with a deliberate loss on client 1 every seven ticks.

```sh
python3 tools/network_study.py --build build/headless --players 8 --ticks 120 --drop-every 7
```

Open `build/headless/network-study/index.html` to compare the two timelines. The **Send** row shows server dispatch. The numbered rows show client delivery. Select a cell to inspect one client and tick in both runs. Switch between exact delivery and convergence to see when a newer verified snapshot covers a gap.

The [dispatch sweep](research/NETWORKING.md#dispatch-sweep) tests **server dispatch p99 below 25 ms** with strict recovery. Use a Release build for measurements. This command runs three trials per count and writes the results to a new file.

```sh
cmake -S . -B build/udp -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/udp -j --target breach siege_server siege_client
python3 tools/dispatch_sweep.py --build build/udp --players 320 400 432 --out build/udp/results.jsonl
```

The [dense-scene baseline](research/BASELINE.md) isolates simulation, UDP replication and the full server. Open `build/udp/baseline.html` after the first command below to inspect the archived trials by tick. The second command records a fresh comparison with one and two load generators.

```sh
python3 -B tools/baseline_report.py research/results/baseline/loopback.jsonl --html build/udp/baseline.html
python3 -B tools/baseline.py --build build/udp --players 320 336 --out build/udp/baseline.jsonl
```

Use `--compare-snapshots` with the baseline runner to measure [lossless position encoding and fragmentation](research/SNAPSHOTS.md). Open the archived comparison with `python3 -B tools/baseline_report.py research/results/snapshots/positions.jsonl --html build/snapshots.html` and load `build/snapshots.html` in a browser.

The [Linux batching study](research/BATCHING.md) compares `sendto` with 32 datagrams per `sendmmsg` call. Open the report and select a pass count to inspect missed commands, server buffer drops and interface rates.

```sh
python3 -B tools/baseline_report.py research/results/batching/linux.jsonl --html build/udp/batching.html
```

The [interleaved read experiment](research/INTERLEAVING.md) checks whether the server can keep up with incoming commands while sending snapshots. Select a failed trial, then **First missed input** and **Input send tick** to see the earlier dispatch when the workers were scheduled to send those commands.

```sh
python3 -B tools/baseline_report.py research/results/interleaving/short.jsonl --html build/udp/reads.html
```

The [receive buffer comparison](research/BUFFERS.md) holds the send and read schedules fixed and measures the kernel-reported server buffer size. Select a roster and run in the offline report to compare throughput, late commands and UDP drops.

```sh
python3 -B tools/baseline_report.py research/results/receive-buffers/linux.jsonl --html build/udp/buffers.html
```

The [EC2 capacity study](research/CAPACITY.md) repeats the larger buffers on separate machines. 1,296 players passed three five-minute trials.

The [fanout study](research/FANOUT.md) compares early repairs, two parallel senders and lossless delta snapshots. Replay the 1,440-player comparison offline and select **Next early repair** in the tick viewer.

```sh
gzip -dc research/results/ec2-fanout/isolated-series-6.jsonl.gz > build/fanout.jsonl
python3 -B tools/baseline_report.py build/fanout.jsonl --html build/fanout.html
```

The [receive timing study](research/RECEIVE.md) adds per-tick input windows, OS buffer-drop counters and opening and closing clock samples. Inspect a failed trial with the same viewer.

```sh
python3 -B tools/baseline_report.py research/results/baseline/host-1.jsonl --html build/udp/receive.html
```

To split a match across machines on a trusted private network, use [independent client groups](research/NETWORKING.md#independent-client-groups) or [capture a complete series on each host](research/BASELINE.md#independent-hosts). The server defaults to `127.0.0.1`. An explicit `--bind` selects a private interface. Each headless worker takes `--server`, `--player` and `--count`. The [match verifier](tools/verify_match.py) checks every group against the server log.

The [protocol and measurement decisions](research/NETWORKING.md) explain clock uncertainty, loss recovery and timing boundaries. The `loopback` CTest label requires permission to bind sockets on `127.0.0.1`.

## macOS graphics build

A C++20 renderer for macOS using Vulkan 1.3 through MoltenVK. Install CMake 3.24+, Xcode command line tools and the Vulkan SDK with glslc, MoltenVK and the Khronos validation layer.

```sh
cmake -S . -B build -DENGINE_BUILD_GRAPHICS=ON
cmake --build build -j
./build/editor
```

Run `./build/player "$HOME/Games/My Game"` to play a saved project directly. The editor and player share a scene format and 60 Hz runtime. The player also builds with `-DENGINE_BUILD_TOOLS=OFF`. You can [edit a surface shader during Play](docs/EDITOR.md#edit-a-surface-shader-during-play) and [export a relocatable macOS game](docs/PACKAGING.md) with the shader compiled into the package.

### Siege

Try [live probe lighting](engine/renderer/README.md#live-probes-in-applications) with `./build/battlefield --play --players 256 --live-probes`. The same option works in the editor, player and on foot in `globe`. A Vulkan adapter without ray queries uses standard lighting.

**Play** with `./build/battlefield --play`. Move the Coral captain with **WASD**, hold **Space** to strike, press **F** to spectate and **R** to restart. Each knockdown earns one point. Most points in 30 seconds wins. Combat runs locally. Run `python3 -B tools/cinder_demo.py` for a camera tour and the archived EC2 comparison, or `python3 -B tools/live_battlefield.py` for the live UDP movement test.

**Breach** without flags opens a 2,048-soldier replay at [Cinder Gate](research/BATTLEFIELD.md#cinder-gate-at-dusk). Fly with **WASD**, drag to look and use **Q/E** to descend or ascend. **Space** pauses the armies, fires and sky while the camera stays free. **T** switches between toon and PBR. **O** toggles outlines.

![Two armies and their standards at Cinder Gate at dusk](research/results/cinder-gate/breach.png)

Choose `--camera breach` for the attackers' view, `--camera gate` for the defenders or `--camera overview` for the full field. Use `--scene classic` for the original daylight scene and camera. Add `--fps 30` to cap presentation while the recording stays at 60 ticks per second.

Record inputs with the headless runner and view the same encounter from any camera. The viewer verifies the checksum at every tick before opening the window. See the [crowd scaling curve and draw comparisons](research/BATTLEFIELD.md) for measurements and reproduction instructions.

```sh
./build/breach --players 8192 --ticks 720 --seed 2026 --record build/army.trace
./build/battlefield --replay build/army.trace --time 2.5
./build/battlefield --replay build/army.trace --camera overview --time 2.5 --capture build/army.png
```

### Live battlefield

Run the [live launcher](tools/live_battlefield.py) with Python 3.9+ after the graphics build. It starts a local UDP server and follows one of 64 players for a minute.

```sh
python3 tools/live_battlefield.py --player 12
```

Use the **arrow keys** to steer the marked soldier and **Space** to resume recorded commands. **WASD** flies the camera away and **F** returns to follow. **P** toggles local prediction, **I** toggles remote interpolation, **H** hides the overlay and **Escape** exits.

To play through a single UDP endpoint, run `python3 tools/live_battlefield.py --split --player 12`. Headless workers drive the other soldiers. Your soldier starts idle, the arrow keys move it and Space returns it to idle. The viewer needs no replay in [this mode](research/NETWORKING.md#one-player-with-headless-bots).

The gold diamond marks the controlled player. The mint ring tracks the latest confirmed position. Pink flashes show prediction corrections. See [live diagnostics](research/NETWORKING.md#live-battlefield) for the timing controls, loss settings and frame traces.

The right panel shows the roster, visible units and GPU time alongside dispatch p50 and p99, missed tick deadlines and outbound snapshot bandwidth. [Compare the HUD to the server trace](research/PLAYABLE.md#inspect-live-network-performance) using `--metrics`, `--server-trace` and `--frame-trace`.

### Other scenes

Run `./build/animation_preview` to inspect the infantry up close. **Tab** switches between walk and idle, **Space** pauses, **F** steps one tick and **B** shows the unposed mesh. Use **R** to restart, **C** to reset the camera and **T** to switch shading. See [skeletal animation](docs/ANIMATION.md) for the glTF export settings, sampler API and validation checks.

Run `./build/world` for the island. **Space** pauses or resumes the courier and **F** advances one tick. Editing and camera movement still work while paused. **Tab** hides the tools, **B** toggles selection boxes, and **P** toggles the courier path. Right-drag to look, fly with WASD and Q/E, and press **C** to return to the starting view. [Controls and world files](docs/EDITOR.md) cover editing and saving. The same debug overlay draws rigid-body bounds in Impact with **B** and live network counters over the tracked Siege player with **H**.

Run `./build/impact` to fire a projectile through a wall of loose blocks. **Space** starts or pauses the shot, **F** advances one tick and **R** rebuilds the world and replays the shot. Press **T** to switch between toon and PBR. Use `./build/impact --preview build/impact.png` to capture the collision at tick 43. This example builds with physics and graphics enabled, including with Siege disabled.

Run `./build/windward` for a stylized low-poly castle courtyard. Press **T** to compare toon and PBR, and **O** to toggle toon outlines. See the [Windward Gate study](research/TOON.md) for matched captures and timings.

Run `./build/zine` for **Breakers**, a punk collage version of the courtyard. Press **Space** to freeze the guards and ink while flying the camera, **T** to compare with toon shading and **O** to toggle the outlines and cut-paper edges. The shields, jackets, helmets, axes and crests update at 4, 6, 8, 10 and 12 Hz respectively. Capture one second of poses with `./build/zine --capture build/poses`. Regenerate the five original guard meshes with `python3 tools/zine.py`.

Run `./build/gatehouse` to see physically based shading on a medieval courtyard and five reference spheres. See the [material comparisons and frame costs](research/PBR.md). Run `./build/playground` for the animated observatory.

The scene demos share [controls and camera settings](apps/sandbox/controls.h). Move with WASD, hold Shift for speed, drag the left mouse button to look around, and use Q/E to descend or ascend. The camera can fly through objects. Escape exits each demo, including the minimal `./build/triangle` example. See [how to rebind a key or mouse button](engine/input/README.md) for per-demo overrides.

Run `ctest --test-dir build --output-on-failure` with a desktop session and Metal access. Add `-L desktop` to isolate graphics tests, including [failed submission recovery](tests/frame_recovery.mm). Use `-LE desktop` to skip windowed tests. If CMake finds Python 3.9+, it also enables the [benchmark checks](tests/battlefield_profile.py).

The [CI workflow](.github/workflows/ci.yml) tests Linux headless builds with GCC, Clang sanitizers and Siege disabled in a separate build. The macOS job compiles the renderer and shaders and runs the tests that need no desktop.

## Profiling

Compare sparse sets and chunked archetypes with the [headless ECS benchmark](research/ECS.md). Run `./build/headless/ecs_bench --verify` to check the engine against the same movement and effect workloads as both prototypes.

See the [playground benchmark](research/PROFILING.md) for repeatable CPU and GPU measurements, allocation coverage and JSON export.

Use the [renderer benchmarks](docs/RENDER_BENCHMARKS.md) to fly through Intel Sponza and Amazon Bistro, compare the same camera across builds, or run the Khronos material checks. The scenes download on demand.

## Building a scene

Start in [apps/sandbox/playground.cpp](apps/sandbox/playground.cpp). The [public API](engine/renderer/include/engine/engine.h) owns the window and GPU resources. Load assets once, then pass a camera, a span of draw items and `Lighting` to `render` each frame. A separate primary point light is optional. Coordinates use Y up and a default view down negative Z. Rotations are in radians.

- The [asset pipeline](docs/ASSETS.md) reads the active scene of local glTF 2.0 or GLB files with [cgltf 1.15](third_party/cgltf.h) (MIT), or a cooked `.emodel`. `load_model` returns one draw per node and primitive with composed transforms and imported materials. Pass a `ModelInfo` pointer to also receive bounds, triangle counts, perspective cameras and directional, point or spot lights. `load_mesh` merges the transformed geometry for a single material or picking.
- Base color and emission use sRGB. Normals and packed data use linear channels. The renderer shares images, meshes and texture sets. It adds descriptor pools as needed. Every `load_model` call returns independently editable draws. A zero handle or empty draw list indicates failure. Read `app.asset_error()` before the next load.
- The engine owns loaded assets. At a scene change, `app.release_assets()` waits for GPU work, frees all loaded assets and invalidates their handles. Rebuild draw lists after release. Closing the engine also frees its assets. See [asset ownership and allocation measurements](research/ASSETS.md).
- PBR and tone mapping are built in. Apps can [supply surface and fullscreen shaders](engine/renderer/README.md) when opening a window. The [sandbox styles](apps/sandbox/styles.h) define the toon, unlit and collage effects.
- The [reference path tracer](engine/renderer/README.md#reference-path-tracer) renders static scenes offline. Run `path_trace bounce --size 256x256 --samples 128 --bounces 6 --grid 2 --compare --checkpoints` for a self-contained [linear HDR comparison with Vulkan](docs/RENDER_BENCHMARKS.md#reference-path-tracing-measurements).
- [GPU-driven geometry](engine/renderer/README.md#gpu-driven-geometry) builds separate camera and shadow draw lists. Run `render_bench bistro --geometry gpu --aa temporal --profile-graph --compare-geometry` to see counts and [check moving views against the unculled reference](docs/RENDER_BENCHMARKS.md#gpu-driven-geometry-measurements).
- [Clustered forward rendering](engine/renderer/README.md#clustered-forward-rendering) assigns local lights on the GPU. Pass `Lighting::points` and `Lighting::spots` to use the built-in shader or read the same lists in a custom surface. Run `render_bench bistro --lights 1024 --profile-graph --compare-lights` to [compare against every light](docs/RENDER_BENCHMARKS.md#clustered-forward-measurements) before tone mapping.
- [Temporal AA](engine/renderer/README.md#temporal-anti-aliasing) uses camera, object and skeletal motion. Set `Lighting::temporal_aa` to true and keep object IDs stable. In the interactive globe and render benchmark, press T to compare spatial and temporal AA or V to inspect motion, rejection and history weight. See the [camera study](docs/RENDER_BENCHMARKS.md#temporal-rendering-measurements).
- The [render graph](engine/renderer/README.md#render-graph) schedules passes and manages attachments and optional frame history. Run `render_bench bistro --profile-graph` for pass timings and allocation sizes.
- Source decoding runs on the caller. The renderer batches mesh and texture copies separately from graphics and supports [one or two frames in flight](engine/renderer/README.md#frame-lifecycle). Two is the default. Use `asset_tool cook` to preprocess source data and `asset_viewer` to compare the results. Rebuild after moving the project because development shader and asset paths are set by CMake.

## Dependency boundaries

- [engine_runtime](engine/runtime/include/engine/runtime.h) runs interactive sessions with fixed steps, pause, single-step and bounded catch-up. Island and [Impact](games/impact/include/impact/world.h) publish immutable snapshots for their views. The authoritative server and offline replay retain their own tick policies.
- [engine_assets](engine/assets/include/assets/library.h) resolves names under an asset root and supports shared, immutable CPU imports in headless builds. Graphics builds always include it. See [asset lifetime](docs/ARCHITECTURE.md#asset-lifetime) for the difference between a source name, CPU data and a GPU handle.
- [engine_terrain](engine/terrain/include/engine/terrain.h) generates and samples heightmaps and intersects camera rays with the triangles drawn by the renderer. [island_world](games/island/include/island/world.h) owns starting spots, resource patches and courier routing. [island_storage](games/island/storage/include/island/storage.h) reads and writes maps. All three run headlessly.
- [engine_planet](engine/planet/include/engine/planet.h) generates planets and their [ground](engine/planet/include/engine/surface.h). [engine_planet_region](engine/planet/include/engine/regions.h) adds physics all over them and [engine_planet_view](engine/planet/view/include/engine/landscape.h) draws them from space to the ground. See [how they fit together](docs/ARCHITECTURE.md#planets). The first two run headlessly.
- [engine_tools](engine/tools/include/engine/overlay.h) provides Dear ImGui panels and projected debug annotations. The [renderer backend](engine/renderer/vulkan/overlay.cpp) composites the UI after tone mapping. With `-DENGINE_BUILD_TOOLS=OFF`, `world` still loads and runs maps with camera controls and leaves files untouched.

- [engine_ecs](engine/ecs/README.md) provides a single-threaded world with chunked archetypes, typed queries and deferred structural changes. Games supply the components and rules.
- [engine_simulation](engine/simulation/README.md) provides fixed-capacity tick history and resolves collisions between equal-sized squares and static rectangles on an integer plane. Games choose the snapshot contents, units, map and order of movement.
- [engine_animation](engine/animation/include/engine/animation.h) builds immutable skeletons and compressed clips with ozz. [engine_gltf_animation](engine/assets/animation/include/assets/animation.h) imports a skin, its inverse bind matrices and linear joint clips. The main and shadow passes blend up to four influences per vertex. [Battlefield playback](apps/battlefield/playback.cpp) bakes two shared 32-frame clips at startup.
- [engine_physics](engine/physics/include/engine/physics.h) provides an independent Jolt world with static and dynamic boxes and spheres. Distances are meters. Call `step()` once per fixed tick (60 Hz by default). Store body handles in ECS components, remove bodies when despawning and copy the sampled pose into `Draw.position` and `Draw.rotation`. A supplied unit quaternion overrides yaw. Siege's authoritative collision and replay remain integer-based.
- [engine_input](engine/input/README.md) exposes physical keys, button drags and signed axes. Applications map these to actions. The camera controller takes movement and look values without depending on a window.
- [siege_simulation](games/siege/include/siege/world.h) owns the siege rules, spawn layout, commands and [snapshot publication](research/SIMULATION.md#snapshot-ownership). The [sawmill](apps/headless/sawmill.cpp) links the same ECS and collision libraries directly.
- The playground uses the public `engine` target, which exposes input and rendering types. The renderer privately uses `engine_asset_io` for prepared assets, `engine_platform` for OS services and Vulkan for drawing. The low-level triangle and graphics tests opt into `engine_vulkan`.
- [battlefield_playback](apps/battlefield/playback.cpp) converts Siege snapshots into [engine_scene](engine/scene/include/engine/scene.h) instances. When animation or CPU asset loading is disabled, it uses a procedural fallback. Live interpolation and offline replay both run headlessly. The [viewer](apps/battlefield/main.cpp) owns timing, controls and graphics handles.
- [engine_udp](networking/include/engine/udp.h) provides IPv4 UDP sockets on macOS and Linux. [siege_protocol](games/siege/include/siege/protocol.h) owns the wire format and assembly rules. [battlefield_feed](apps/battlefield/live_feed.cpp) connects the [client worker](apps/network/client.cpp) to the viewer without linking Vulkan.
