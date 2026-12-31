# Engine architecture

A game must be able to advance a tick in a test, on a server or in a window. The game owns what happens on that tick. The application decides when to run it and where the result goes.

## Where code belongs

| Change | Owner | Example |
| --- | --- | --- |
| Reusable data structures and algorithms | `engine/` | [ECS](../engine/ecs), collision, skeletal sampling, rigid bodies, heightmap generation |
| Interactive session and fixed-step scheduling | `engine/runtime/` | [Clock and frame loop](../engine/runtime/include/engine/runtime.h) |
| Project files, component metadata and play sessions | `engine/project/` | [Schema and ECS bridge](../engine/project/include/engine/project.h), [document history and conflict handling](../engine/project/document.cpp) |
| Scene authoring and playback | `apps/editor/`, `apps/project/` | Hierarchy, transform tools, inspector, asset binding and the [shared view](../apps/project/scene_view.cpp) |
| Planets: generation, ground, physics by hex, drawing at every scale | `engine/planet/` | [Surface](../engine/planet/include/engine/surface.h), [regions](../engine/planet/include/engine/regions.h), [landscape](../engine/planet/view/include/engine/landscape.h) |
| Source names, imports and runtime files | `engine/assets/` | [Asset pipeline](ASSETS.md) and [CPU library](../engine/assets/include/assets/library.h) |
| Reusable network transport | `networking/` | [UDP sockets](../networking/include/engine/udp.h) |
| Game rules and identity | `games/<game>/` | [Siege commands and snapshots](../games/siege/include/siege/world.h), [Island sites and routes](../games/island/include/island/world.h) |
| Game data formats | Separate game libraries | [Siege replication](../games/siege/include/siege/replication.h), [Island map files](../games/island/storage/storage.cpp) |
| Pacing policy, input, network sessions and file paths | `apps/` | [Island session](../apps/world/main.cpp), [server](../apps/network/siege_server.cpp), [client](../apps/network/client.cpp) |
| Game presentation | Views and inspectors in `apps/` | [Battlefield playback](../apps/battlefield/playback.cpp), [Island view](../apps/world/view.cpp) and [controls](../apps/world/tools.cpp) |
| Drawing and UI integration | `engine/scene/`, `engine/renderer/`, `engine/tools/` | Scene data, GPU resources, panels and projected debug annotations |

Dependencies point from applications to games and reusable libraries. An engine library never imports a game or an application. Link the smallest CMake target that supplies the feature. The target named `engine` is the window and graphics API. Headless code can use `engine_ecs`, `engine_simulation`, `engine_terrain`, `engine_animation` or `engine_physics` independently.

## Project lifetime

The [scene editor](EDITOR.md), player and headless runner all register the same game module against `engine_project`. The library depends on the ECS, math and input. The game supplies component types, field metadata and fixed-step systems. A registered field drives validation, text I/O, live reload and its inspector widget.

`Project::scene` is the canonical path of the saved startup scene. The editor, player and headless runner all start there. [Changing the startup scene](EDITOR.md#work-with-scenes) validates the destination against the game schema and updates the manifest. `Document::path()` tracks the open file independently for saving and hot reload. A switch validates the new file before replacing the current scene, file baseline and undo history. The editor keeps the camera view, selection and collapsed branches in memory by scene path.

Each Play session copies its systems and materializes a fresh ECS world from the open scene. Authored IDs persist in the scene file. ECS handles stay local to one run. The bridge assigns temporary IDs to game-created objects with a `Pose`, then mirrors registered values into a view of the running world. The editor and player render this view. A game can keep internal ECS components private by leaving them unregistered.

The [hierarchy](../engine/project/include/engine/hierarchy.h) resolves parent IDs into world matrices and their inverses. Gameplay systems edit local `Pose` values. `Identity::parent` contains the parent ID or zero at the root. Build a `Hierarchy` from `session.scene()` after a tick and read `tree.at(id).world` for each object. The player, inspector handles, camera, lighting and [mesh picking](../apps/editor/picking.cpp) share this convention. Composed matrices go straight to the renderer so rotated children retain the effect of nonuniform parent scale.

Camera and sun entities retain the angle convention of the original scene format. Positive yaw looks toward +X. The hierarchy converts that local yaw to a right-handed rotation before applying parent transforms. Cameras keep a level horizon. Runtime destruction of a parent removes its visible branch from the play session.

The editor compares a valid external scene with the previous authored values before updating the running world. Only changed fields cross that boundary. Changing parent links or adding or removing entities or components on disk takes effect after Stop. Runtime inspector writes and spawned objects disappear when the session ends.

The editor and [exporter](PACKAGING.md) share the [project shader compiler](../apps/project/surface_compiler.cpp). The editor keeps the previous pipeline active until a replacement succeeds. Export compiles the saved source into the package. The player reads compiled shaders beside its executable and has no compiler dependency.

## Interactive lifetime

[Island](../apps/world/main.cpp) and [Impact](../apps/sandbox/impact.cpp) call `engine::runtime::run` with a session factory. The application opens its window first. The runtime constructs the session, then starts the clock so asset loading consumes no simulation time. Every frame follows the same order.

1. `input(elapsed)` polls the window, updates the camera and returns a command. Quitting skips the rest of the frame.
2. The runtime calls `step()` once per due tick. A paused session still accepts input and redraws. Single-step advances exactly one tick and stays paused. On restart the application rebuilds its world and the clock clears its fractional tick.
3. `present(frame)` reads a snapshot. The frame includes the number of executed steps, discarded intervals and the remaining fraction of a tick. The session can continue, complete a capture or report a failure.

The session owns its view and optional overlay. C++ destroys them on return or exception while the graphics device is still alive. The application owns the document and the final save. A failed capture never writes a map.

Both demos use 60 Hz. Island executes up to three ticks per frame and Impact up to six. A stall discards excess wall time and preserves the fractional remainder. The world's tick advances only for work it actually performs. Siege keeps its authoritative deadline scheduler, exact replay ticks and measured UDP dispatch path separate from this interactive policy.

## From a tick to a frame

The game thread calls `world.snapshot()` and publishes a `std::shared_ptr<const Snapshot>`. Readers can retain it across another tick, a restart or world destruction. Repeated reads of unchanged state share the same allocation. Each game chooses the snapshot contents. Only the owner thread calls the world. If a reader runs on another thread, the application transfers the published pointer through a synchronized queue.

**Siege** publishes snapshots. The server encodes them using `siege_protocol` and sends them through `engine_udp`. The client and replay viewer share `battlefield_playback`, which turns sampled state into [scene data](../engine/scene/include/engine/scene.h) without opening a window. Only the graphics application uploads assets and submits draws. Game and network IDs live outside ECS handles, which are local to one world.

**Impact** keeps Jolt body handles and ECS entities in the [headless world](../games/impact/world.cpp). Its snapshot contains poses, collider shapes and piece descriptions. The view chooses meshes, colors and materials. Debug bounds come from the same collider geometry. Replaying the shot replaces the simulation while the window and loaded assets survive.

**Island** publishes a tick, courier position and shared map. The inspector calls validated world operations such as `place`, `update` and `sculpt`. An edit while paused changes the map at the same tick. The map is shared across courier ticks, and the heightmap is shared across site and water edits. Only a different heightmap triggers a ground mesh upload. The application watches the authored revision for [autosave](EDITOR.md#world-files).

The renderer composites any pending UI after tone mapping. The [Vulkan adapter](../engine/renderer/vulkan/overlay.cpp) owns backend initialization and submission. The [overlay](../engine/tools/overlay.cpp) owns the ImGui context and input.

## Planets

Three libraries build on each other. A server links the first two and never sees a window.

| Target | Contents |
| --- | --- |
| `engine_planet` | Generates, saves and loads a planet. `Surface` gives the exact ground, water and rivers at any point, identical on every machine. |
| `engine_planet_region` | `Regions` runs physics around any number of characters and bodies and hands them over as they cross from hex to hex. `Region` is the physics of one hex. |
| `engine_planet_view` | `Landscape` draws the planet from space to the ground for a `Viewer` and loads detail in the background. |

For reproducible worlds, link the `engine_planet` CMake target. Its floating-point settings also apply to callers that compute sample coordinates with [inline vector math](../engine/planet/include/engine/planet_math.h). Fusing a multiply and add can change the final height by changing the point being sampled. The [generator](../engine/planet/generate.cpp) draws each plate’s speed before its axis so compiler evaluation order cannot change the seed sequence. The [planet](../tests/planet.cpp) and [ground](../tests/planet_walk.cpp) tests check the resulting bits independently.

A game owns its characters, controls, camera and rules, such as who can swim. It passes a `Viewer` to `Landscape::follow` each frame, takes the result of `Landscape::frame`, adds its own draws with `Viewer::put` and renders them together. [One test](../tests/planet_view.cpp) does exactly this with engine libraries alone, and [another](../tests/planet_regions.cpp) moves several things across hex borders without a window. The [planet editor](../apps/planet/main.cpp) is one such application, with a simple test character.

`Surface::with_foundation` returns a new planet with a level disc and a sloped edge. For live changes the editor builds an `Edits` transaction with `Surface::level_pad` or `Surface::dig` and applies it through `Landscape::apply`. This waits for pending terrain work and keeps the generated arrays and unaffected meshes. The renderer refreshes terrain and forest tiles intersecting the old or new edit footprints, including the margin used for slope queries. Building-only changes leave the terrain cache intact. Terrain meshes, physics and tree placement share the same ground samples. Planet format 2 stores the surface version, foundations and next ID alongside the original arrays under one checksum. Unedited planets still use format 1. Removing the last pad preserves the next ID.

Format 3 adds solid building parts keyed by foundation ID. Each box has dimensions, a color and a position in meters east, up and south of the pad center. The footprint must fit within its pad. `Surface` computes the world transforms once. `Region` creates nearby fixed bodies and `Landscape` draws the same boxes. The globe app defines the shelter layout. Saves without buildings still use formats 1 and 2.

Format 4 adds independent cave pockets with a center, tangent heading, elevation and length. The terrain lattice forms the ramp and floor. A closed rock mesh forms the arch and supports movers above it. Rendering and physics share that mesh. `Surface::sample` and `height` follow the floor, while `exterior` and `ground` include the roof for picking and landing. The editor reserves a dry 30 m radius around each pocket to keep future extensions away from other edits.

The headless simulation calls `Surface::apply` between ticks with readers stopped. The surface and planet must belong to the same world. Each transaction rebuilds an in-memory index of the edits in 512 m Cartesian bins. A footprint belongs to every bin it intersects. Queries for nearby solid parts use their centers and include their bounding radii. Active physics regions refresh support on the next tick even if no mover has traveled. Regions that missed multiple changes discard their cached terrain tiles. The renderer streams cave meshes and the shared building cube within 2.1 km and draws objects within 2 km plus their bounds. Saved records and CPU geometry stay in memory.

[World interaction](../engine/planet/include/engine/interaction.h) uses planet coordinates in meters. `raycast` finds the nearest filtered hit and `overlap` tests a sphere against trunks, building parts and game-supplied player or object spheres. Trees use site IDs and buildings use foundation IDs. Queries that include trees have a 128 m limit. Clip rays to terrain and water in the caller. The editor does this when picking. Pass the same `Interaction` to `plan` for preview and again before applying it to the current surface. A rejected command leaves the world unchanged. Games own their object identities and supply building layouts.

The headless forest generator assigns one candidate to each tile at `tree_level(surface)`. Query `trees(surface, tile)` for one site or up to four levels of descendants. A tree's site identifies it within the generated world. `Region` includes trunk collision in the ground compound. `Landscape` streams the same sites in larger batches with three mesh detail levels. Only nearby trees cast shadows. Branches, roots and foliage are visual.

The planet's fullscreen resolve uses scene depth to apply distance haze to all opaque surfaces before compositing clouds and tone mapping. Game objects drawn with the frame's lighting receive the same haze as terrain and water. Opaque surface shaders should write linear color with alpha one and leave haze to the resolve.

The fifth argument to `Landscape::frame` is water time in seconds. A 64-second cycle animates ocean highlights, shoreline wash and downstream river flow independently of clouds. The shader uses physical depth for color and estimates bank distance from the depth gradient. Waves perturb shading only. Physics still uses the saved water levels. Near the surface, distance haze goes from teal to blue and low elevations collect mist. The resolve fades to the orbital atmosphere as the camera climbs.

Pass `true` and elapsed seconds to `Landscape::frame(viewer, sun, true, seconds)` to draw moving clouds and their shadows on land and water. The caller owns the clock. A fixed time holds the cloud field still for previews and replays. The sky and ground shaders sample the same seeded field in planet coordinates. The sky stops at scene depth and the ground samples toward the sun.

Each tick, `Regions` checks the positions, sizes and speeds of movers in planet coordinates. When two movers in different hexes can touch, each world simulates a temporary copy of the other mover from the same starting state. Only the owning world keeps the result. This also covers three-way corners and movers that have crossed a border but have yet to change worlds. Fixed bodies stay local to their hex.

## Asset lifetime

| Value | Owner and lifetime |
| --- | --- |
| Asset ID such as `battlefield/footman.gltf` | Relative to the content root. Portable across machines with the same asset tree. A rename requires updating stored references. |
| CPU mesh or model | An [assets::Library](../engine/assets/include/assets/library.h) caches immutable imports. A retained reference survives `clear()` and library destruction. |
| GPU mesh or texture | A renderer owns its uploads. Draws borrow handles valid for one engine and one asset generation. `release_assets()` invalidates them. `release_mesh()` frees one generated mesh, once the last frame is done with it. |

The renderer and CPU library share root-relative path resolution. `engine_assets` handles scene traversal, geometry, mip generation, block compression and cooked serialization. `engine_images` provides native image codecs on Windows and macOS. `engine_asset_io` combines them for offline cooking and source imports. The Vulkan renderer [schedules one or two frames in flight](../engine/renderer/README.md#frame-lifecycle). It records transfers separately, retains CPU data until successful submission and retires replaced mesh storage on the completion timeline. Restarting a simulation leaves GPU residency intact. See [asset sharing and release](../research/ASSETS.md).

The optional [glTF animation importer](ANIMATION.md) joins `engine_assets` and `engine_animation`. A sampler writes matrices in mesh palette order. The viewer passes these to the renderer. Game snapshots and UDP messages stay independent of skeletons, clip files and GPU state.

The [character controller](CHARACTER.md) reports velocity after resolving collisions. A game can pass its horizontal magnitude to the [locomotion sampler](ANIMATION.md#blend-locomotion). Neither library links the other. The [headless integration test](../tests/character_motion.cpp) drives an imported rig into a wall and then along it to check both transitions.

## Adding another game

Start with an [external project](EDITOR.md#add-game-code). Its `src/game.cpp` registers gameplay without changing the engine. Keep the rules testable without the editor. For example, a survival game would own harvesting, inventory and settlement rules. It can reuse terrain sampling and the ECS while choosing its own save IDs and network protocol. For a dedicated application like Siege, put its headless library in `games/` and its executable and custom presentation in `apps/`.

## Check the boundaries

Run all three games' CPU checks without opening a window.

```sh
cmake -S . -B build/headless -DENGINE_BUILD_GRAPHICS=OFF
cmake --build build/headless --parallel
ctest --test-dir build/headless -R '^(runtime|island|impact|publication|asset_library|infantry)_test$' --output-on-failure
```

Run the Island logic and file tests without graphics, Siege or third-party runtimes.

```sh
cmake -S . -B build/island-cpu -DENGINE_BUILD_GRAPHICS=OFF -DBUILD_SIEGE=OFF \
  -DENGINE_BUILD_ANIMATION=OFF -DENGINE_BUILD_PHYSICS=OFF -DENGINE_BUILD_ASSETS=OFF
cmake --build build/island-cpu --target terrain_test island_test island_storage_test
ctest --test-dir build/island-cpu -R '^(terrain|island|island_storage)_test$' --output-on-failure
```

On a [graphics-capable Mac](../README.md#macos-graphics-build), configure a separate build with `-DENGINE_BUILD_GRAPHICS=ON -DENGINE_BUILD_TOOLS=OFF -DBUILD_SIEGE=OFF` and build the `world` target. Maps load read-only and the camera still works. `BUILD_ISLAND=OFF` omits the island game and its viewer while keeping the terrain library available. `BUILD_IMPACT=OFF` does the same for Impact and physics. See the [standalone build](../README.md#headless-build) to test the engine independently.
