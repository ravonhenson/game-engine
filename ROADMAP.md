# Engine and castle siege roadmap

The [renderer roadmap](docs/RENDERER_ROADMAP.md) covers six implemented stages, from frame scheduling through the [reference path tracer](docs/RENDER_BENCHMARKS.md#reference-path-tracing-measurements). The [real-time lighting roadmap](docs/RENDERER_ROADMAP.md#real-time-lighting-roadmap) follows in order with [DDGI](docs/RENDERER_ROADMAP.md#ddgi-build-order), local light shadows, scene reflections and area lights. DDGI has [CPU-filled probes and shared lookup](engine/renderer/README.md#diffuse-probe-lighting), [optional GPU acceleration structures and probe rays](engine/renderer/README.md#gpu-probe-rays), [live hit lighting and blending](engine/renderer/README.md#live-probe-lighting), [last-frame feedback](engine/renderer/README.md#last-frame-probe-feedback), [probe classification and relocation](engine/renderer/README.md#probe-states), [fast response to edits](engine/renderer/README.md#fast-changes) and [nested scrolling grids](engine/renderer/README.md#nested-grids). All seven DDGI steps are implemented. Review the [motion measurements](docs/RENDER_BENCHMARKS.md#probe-motion-measurements) before starting local light shadows. Renderer work is independent of the Siege research numbering below.

Engine development starts with the [scene editor](#scene-editor), followed by [character systems](#11-character-systems). The ten Siege research milestones below track the multiplayer study separately. Their open experiments can continue independently.

**Research question** — On fixed hardware, what is the largest sustainable player count N at a castle breach with server dispatch p99 strictly below 25 ms?

The breach is a fully relevant encounter. Every player needs the other N−1 players' tick updates. Count N(N−1) logical recipient updates per tick. Encoding, batching and transport may share work. Dropping distant players or silently reducing the update rate changes the workload. Start with one authoritative server process. Distributed simulation is a later comparison.

The two portfolio deliverables are a renderer capable of displaying a dense medieval battlefield and a reproducible netcode study. Measure their ceilings independently before combining them. Combat complexity is secondary to having a repeatable workload.

## Measurement contract

- **Server dispatch p99 must be below 25 ms.** Start at the scheduled input cutoff and stop after the first send pass for the entire roster. This includes scheduling delay, simulation, publication, encoding and fanout. Keep the absolute 60 Hz schedule so backlog counts. Report input lead, recovery traffic and receiver verification separately. Document clock synchronization and uncertainty for cross-host timings.
- Every scheduled input and every exact remote update must be accounted for. A missed input, inconsistent state, missing acknowledgement or incomplete run disqualifies a strict trial even if dispatch is fast. Use eventual convergence as a separate comparison.
- Fix the tick rate, replication rate, update semantics, input workload, hardware, network conditions, warm-up, run length and repeat count before comparing results. Define required delivery, loss and missed-tick limits. Report timeouts and growing queues so dropping work cannot improve the score.
- Sweep N, repeat near saturation and report the largest passing and first failing counts with P50/P95/P99, sample counts and run-to-run variation. Check correctness and sustained throughput at each point. A tested bound applies to the stated configuration.
- Separate in-process bots, independent network clients and human players. Record server CPU, memory, bytes per client, aggregate bandwidth, serialization cost, packet loss, jitter and corrections. For graphics, record resolution, CPU/GPU frame times, visible animated units, draw calls and GPU memory.

## Ten milestones and intermediate studies

### 1. Repository and build boundaries

- [x] Separate engine modules, sandbox apps, simulation and tests. Keep the triangle and observatory runnable.
- [x] Isolate graphics dependencies behind a CMake option. Use a C++20 simulation target with explicit inputs and no graphics, window, platform or clock dependency.
- [x] Exercise both build configurations and document the dependency direction.

**Exit check:** A clean headless build runs a simulation test without Vulkan, a GPU or a window. The macOS graphics build passes the resize and rendering smoke test.

### 2. Core math, timing and profiling

- [x] Extract shared vector and transform operations. Keep wall-clock pacing outside the simulation.
- [x] Add monotonic timing, structured diagnostics, allocation counters, CPU scopes, GPU timestamps and percentile export. Measure instrumentation overhead.
- [x] Establish baseline frame timings on the existing playground.

**Exit check:** A repeatable run exports machine-readable timings with build, hardware and workload metadata.

[Profiling procedure and limitations](research/PROFILING.md) · [Initial results](research/results/orrery-m2.json)

### 3. Physically based renderer

- [x] Implement glTF metallic-roughness materials, sRGB/linear handling, tangent-space normal mapping and ambient occlusion.
- [x] Implement Cook–Torrance shading with GGX, Smith masking and Fresnel–Schlick. Add HDR targets, tone mapping, environment maps, image-based lighting and directional shadows.
- [x] Build a reference scene with material spheres and castle assets. Choose the visual direction using that scene.

**Exit check:** Capture material and lighting comparisons at fixed exposure with frame costs and no validation errors.

[Gatehouse material study, fixed-exposure comparisons and GPU cost](research/PBR.md)

### 3.5. Stylized battlefield rendering

- [x] Support scene and material choices for PBR, unlit and toon shading.
- [x] Add flat normals, a configurable four-band color ramp, colored shadows, stylized highlights and rim lighting.
- [x] Use atmospheric fog and selective screen-space outlines to separate nearby soldiers from scenery.
- [x] Build Windward Gate and compare toon, PBR, outlines off and fog off at fixed exposure.

**Exit check:** Switch shading and outlines live, capture matched images and report frame costs with validation enabled.

[Windward Gate controls, captures and GPU timings](research/TOON.md)

### 4. Headless fixed-timestep simulation

- [x] Extend the boundary test into a world with stable player IDs, movement, collisions and a repeatable breach workload.
- [x] Support seeded agents, input recording, replay checksums and immutable render snapshots. Run paced or as fast as possible.
- [x] Build a Linux headless runner and verify repeatability on a documented configuration.

**Exit check:** Replaying the same inputs reproduces the recorded state checksums without a graphics process.

[Breach workload and Linux/macOS replay verification](research/SIMULATION.md)

### 4.5. Engine foundations

The siege is the first demo for an engine shared by our games. Review each change separately and keep the milestone 4 replay traces reproducible.

- [x] Choose an in-house entity component system (ECS) for the engine.
- [x] Use [world-local entity handles](engine/ecs/include/engine/entity.h) with a 32-bit index and a 32-bit generation. Keep save and network IDs optional and let each game define ownership.
- [x] [Compare sparse sets and chunked archetypes](research/ECS.md) on breach movement and temporary effects.
- [x] Adopt [chunked archetypes](engine/ecs/README.md) with contiguous component columns, storage-order iteration and deferred structural changes.
- [x] Register trivially copyable component types per world and [calculate aligned 16 KiB chunk layouts](engine/ecs/README.md#component-registration).
- [x] Allocate chunks and place entities. Keep handles valid when rows move.
- [x] Implement [migration, typed queries and deferred structural changes](engine/ecs/README.md#using-a-world). Verify Siege replay results after changing physical row order.
- [x] Separate [engine collision code](engine/simulation/README.md) from [Siege rules, map geometry and spawning](games/siege/world.cpp). Keep game headers and targets out of engine dependencies.
- [x] Run a [sawmill conveyor](apps/headless/sawmill.cpp) using the same ECS and collision grid with Siege and graphics disabled.
- [x] [Cache shared meshes, models, images and texture sets](research/ASSETS.md). Give the engine ownership and release assets at scene changes. Reject stale handles and roll back failed loads.
- [x] Separate [physical input](engine/input/README.md) from [sandbox bindings](apps/sandbox/controls.h). Share the [interactive viewer](apps/sandbox/viewer.h) and [camera controller](engine/math/include/engine/camera.h) across demos.
- [x] Let applications supply [material shaders and fullscreen effects](engine/renderer/README.md). Move the [sandbox styles](apps/sandbox/styles.h) into the application.

**Exit check passed.** The sawmill ran with Siege and graphics disabled. The 256-, 2,049- and 8,192-player Siege recordings verified. The triangle and observatory ran, and [21 captured frames](engine/renderer/README.md#verification) covered Gatehouse, Windward and Breakers.

### 5. Instanced battlefield rendering

- [x] Add [GPU instancing, material batching, frustum culling and LOD](engine/renderer/README.md#instanced-draws) with shared skeletal animation.
- [x] [Compare direct, indirect, GPU visibility and wall occlusion paths](research/BATTLEFIELD.md) against individual draws.
- [x] [Replay verified simulation snapshots](apps/battlefield/playback.cpp) at independently controlled frame rates, interpolating between ticks.

**Exit check passed.** The [scaling curve](research/BATTLEFIELD.md) covers 256 to 8,192 animated soldiers with CPU, GPU and memory breakdowns. With all 8,192 in the camera frustum at 1600 × 900 on an Apple M5, direct instancing took 49 draws and 8.70 ms p99 frame time. Visibility only filters render indices. Every recorded tick retains the entire population. Multiplayer latency remains a separate measurement.

### 5.5. Engine hardening before networking

- [x] Make [seeded input reads](games/siege/include/siege/breach.h) repeatable, including on target-change ticks.
- [x] [Publish one immutable snapshot per requested tick](research/SIMULATION.md#snapshot-ownership) and verify reader lifetimes.
- [x] [Recover from rejected GPU submissions](tests/frame_recovery.mm) without waiting on an unsignaled timeline value or counting a failed submission.
- [x] [Schedule one or two frames in flight](docs/RENDER_BENCHMARKS.md#frame-scheduling-comparison) with independent upload commands and submission-indexed profiling.
- [x] [Compile the frame graph](engine/renderer/README.md#render-graph) with resource lifetimes, synchronization, pass inspection, [stable scene IDs](engine/renderer/README.md#scene-identities) and [previous-frame history](tests/graph_history.cpp).
- [x] Add [clustered forward rendering](engine/renderer/README.md#clustered-forward-rendering) with a depth prepass, depth pyramid, GPU point and spot light assignment and [linear HDR comparisons](docs/RENDER_BENCHMARKS.md#clustered-forward-measurements).
- [x] Add [temporal anti-aliasing](engine/renderer/README.md#temporal-anti-aliasing), camera, object and skinned motion, rejection diagnostics, dynamic render scale and [moving coverage checks](tests/temporal_quality.cpp).
- [x] [Separate the Vulkan frame loop](engine/renderer/README.md#frame-lifecycle) from device setup, presentation, pipelines, draw passes and profiling.
- [x] Add [CI builds](.github/workflows/ci.yml), local desktop regression tests and [per-frame CPU visibility checks](research/BATTLEFIELD.md#live-presentation-and-benchmark-checks).
- [x] [Review the handoff to networking](research/SIMULATION.md#handoff-to-networking). Support interpolation from two consecutive ticks without looking ahead in a recording.

**Exit check passed locally.** The 8,192-player, 240-tick recording and both reference PNGs matched Milestone 5 byte for byte. Across 5,400 frames, visible and near counts matched the CPU reference exactly and draw counts matched the archived runs. Linux passed the headless and standalone tests. macOS passed all 20 tests in Release and with AddressSanitizer and UndefinedBehaviorSanitizer.

### 6. Single-process authoritative networking

- [x] Add [tick-indexed history](engine/simulation/README.md#tick-history) and verify [historical Siege positions](research/SIMULATION.md#historical-position-queries) in generated and replayed runs.
- [x] Run the [authoritative server and headless client](apps/network) over loopback UDP. Drive independent per-player sockets from a recorded workload in a separate process. Validate ownership, sequence, deadlines and movement before publication.
- [x] Define a [full-snapshot reference protocol](research/NETWORKING.md) with bounded repairs and exact and convergence scores. Track input queueing, dispatch and receiver completion against scheduled cutoffs.
- [x] [Compare both recovery policies](tools/network_study.py) under controlled downstream delay, jitter and lost fragments. Inspect the same client and tick across runs and check reconstructed states against a reference.
- [x] Drive an [interactive client](research/NETWORKING.md#live-battlefield) from received snapshots. Instrument remote interpolation, local prediction, authoritative corrections and reconciliation in the viewer and per-frame traces.
- [x] Exercise [independent client groups](research/NETWORKING.md#independent-client-groups) beyond loopback and document [clock uncertainty](research/NETWORKING.md#clock-alignment) and [snapshot retention and recovery limits](research/NETWORKING.md#recovery-and-convergence).

**Exit check passed on an isolated bridge.** Two client processes with separate IP addresses verified all 2,505,600 required remote updates over 120 ticks. The server recovered nine injected losses. All three containers shared one Linux VM.

### 7. Dense-scene baseline

- [x] Choose the [dispatch interval](research/NETWORKING.md#how-to-read-the-measurements) and automate [repeated player-count sweeps](tools/dispatch_sweep.py) for the 60 Hz full-roster breach on loopback.
- [x] Compare [simulation, UDP replication and the integrated server](tools/baseline.py) on the same recorded inputs. Measure input timing, CPU use and receiver backlog with one and two workers.
- [x] Archive the [local setup, raw samples and bottleneck analysis](research/BASELINE.md) and add a [tick viewer](tools/baseline_report.py) for dispatch, repairs and missed inputs.
- [x] Measure receive windows, UDP buffer drops, generator headroom and clock offset changes on this Mac. [Repeat the same 336-player breach](research/RECEIVE.md) with two server receive-buffer settings on the isolated Linux bridge.

**Local exit check passed.** Another engineer can reproduce the baseline and inspect the first saturated resource. On the Linux bridge, changing only the server receive-buffer request moved strict delivery from 0/3 to 3/3 passes. The worst passing dispatch p99 was 7.498 ms. The Mac loopback traces also show long send and repair passes leaving no time to receive inputs.

**7b. Independent-host validation complete**

- [x] Repeat the study on [independent hosts](research/EC2.md) and verify [generator headroom, link utilization and clock drift](research/EC2.md#checks-on-the-setup).

The EC2 study identified server socket buffers as the first bottleneck. Sustained capacity remains a separate research question.

### 7.5. Engine hardening before optimization

- [x] Apply the same [ACK deadline](research/NETWORKING.md#recovery-and-convergence) during play and the final drain. Test receipt times on both sides of the boundary.
- [x] Protect replay files from aliased capture and trace paths, including existing hard links.
- [x] Keep completed ticks and [failure details](research/NETWORKING.md#failed-sends-and-scoring) when UDP sends fail. Exclude interrupted runs from performance scores.
- [x] Check sealed commands in both strict sweeps and validate worker samples when importing an archive.
- [x] Separate the [one-player session](research/NETWORKING.md#one-player-with-headless-bots) from replay verification. Exercise a human-controlled endpoint alongside separate bot processes.

**Local exit check passed.** The [review](research/ARCHITECTURE_REVIEW.md) records the original failures. The UDP tests cover a manually steered player, bot and server converging on the same final state. The original Milestone 7 captures retain their original revision and scoring rules.

### 8. Rendering and networking experiments

- [x] Compare [lossless position quantization](research/SNAPSHOTS.md) with the original format. Hold fragment capacity fixed, then double it to isolate the effect of fewer sends.
- [x] Compare [UDP send batching](research/BATCHING.md) at fixed packet sizes and socket buffers. Keep single sends as the default. Both methods lost inputs under receive-buffer pressure.
- [x] Measure [bounded reads between sends](research/INTERLEAVING.md) with the same socket buffers, including their cost inside dispatch and the effect on missed inputs.
- [x] Compare [effective receive buffer sizes](research/BUFFERS.md) with the send method and read limit fixed. Track UDP drops, strict delivery and outbound traffic through 960 players.
- [x] Repeat the larger buffers on [independent hosts](research/CAPACITY.md). 1,152 players passed three five-minute trials with a 16 MiB server send buffer.
- [x] Measure the [fifth snapshot fragment](research/CAPACITY.md#the-fifth-fragment) and repeat 1,296 and 1,440 players with a third worker machine. 1,296 passed three five-minute trials and 1,440 passed two of three.
- [x] [Limit resends per tick](research/CAPACITY.md#resend-limit) without changing the delivery deadline or scoring. Stalled clients no longer delay the server.
- [x] [Test the current resend order and repair isolated ACK gaps before fanout](research/FANOUT.md#which-losses-to-repair-early). The two-process stress control still fails at 960.
- [x] [Compare one and two senders, then absolute and delta snapshots](research/FANOUT.md#what-changed-at-1440-players). At 1,440 players delta8 saved 35.9% of initial datagrams and 44.6% of initial payload bytes.
- [x] [Measure sustained bandwidth](research/FANOUT.md#sustained-outbound-bandwidth) separately from short player sweeps. The private link sustained 1.56 Gbit/s. A post-calibration run at 1,440 stopped with bandwidth pressure and a temporary send failure.
- [ ] Request the send buffer in the server and survive a full one.
- [ ] Compare shared and per-recipient serialization, then vary memory layout independently.
- [x] Compare [wall occlusion and direct instancing at Cinder Gate](research/BATTLEFIELD.md#cinder-gate-at-dusk) on the same replay. Check rendered pixels, frame time, GPU time and memory.
- [ ] Compare state accuracy, tail latency and bandwidth with the baseline. Report regressions and negative results.

**Exit check:** Publish before-and-after curves and isolate the contribution of each retained change.

### 8.5. Engine runtime and in-game tools

This work can proceed independently of the networking experiments. Keep the engine usable by the next game and keep the Siege benchmark workload stable.

- [x] Vendor [ozz-animation and Jolt Physics](third_party/README.md) behind independent build options. Run skeletal sampling and rigid body tests without Siege, a window or Vulkan.
- [x] Bake the shared infantry poses through the animation module. Run a separate [destructible wall sandbox](apps/sandbox/impact.cpp) using ECS entities, fixed-step physics and quaternion rendering.
- [x] Embed [three in-game tools](docs/EDITOR.md) in the existing Vulkan window. Pick and edit resource patches and starting spots with a live inspector and move handles.
- [x] Draw collision shapes in Impact, the courier path in the island sandbox and player network statistics in live Siege.
- [x] Regenerate a heightmap with noise and thermal erosion sliders. Save settings, hand edits and placements, then restore them in the game and in a headless test.
- [x] Separate [game rules, storage, presentation and tools](docs/ARCHITECTURE.md). Run Island tests headlessly, build its viewer with tools disabled and build the engine independently of the games.
- [x] Share the interactive session lifecycle and fixed-step scheduling across Island and Impact. Test pause, single-step, restart and catch-up with a synthetic clock.
- [x] Run the wall collapse headlessly and publish immutable snapshots from Impact and Island. Keep physics and ECS handles on the simulation thread.
- [x] Resolve content by root-relative names and support shared CPU glTF imports. Verify infantry bounds without Vulkan and reject stale GPU handles after scene changes.
- [x] Import [glTF skeletons, inverse bind matrices and linear animation clips](docs/ANIMATION.md). Blend up to four joint weights per vertex in both the main and shadow passes.

**Tooling check** — Move a resource patch, sculpt the ground and change the seed while the game runs. Reopen the world and verify the same sites and hand edits. Keep all three tools optional in game builds.

### 9. Playable breach and portfolio demo

- [x] Play [Cinder Gate](research/PLAYABLE.md) locally with opposing crowds, melee, a spectator camera, cascaded shadows, haze, impact debris and a stylized dusk resolve.
- [x] Show roster size, dispatch p50 and p99, missed tick deadlines, payload bandwidth, visible units and GPU frame time in the [live UDP viewer](tools/live_battlefield.py).
- [x] Package the [scripted demo](tools/cinder_demo.py), [30-second video](research/results/cinder-gate/cinder-gate.mp4) and [technical report](research/PLAYABLE.md) with diagrams, macOS and Linux workflows and a Windows port assessment.

**Exit check:** A viewer can follow the breach, see saturation and trace each displayed claim to a reproducible run.

The local game and the network workload share movement. The EC2 chart measures full-roster movement replication. Its strict delivery results exclude melee, which has no wire format yet.

### 10. Distributed simulation research

- [ ] Keep the single-process baseline. Experiment with partitioning, ownership transfer, synchronization and cross-worker replication under full relevance.
- [ ] Compare latency, throughput, correctness, hardware cost and failure behavior at matched workloads.

**Exit check:** Show where distribution helps or hurts, including the overhead of coordination at the breach.

## Engine development

Make it possible to build a new game in its own project directory. Keep the editor optional and the simulation runnable without graphics. Use Island to test survival mechanics. Games decide what a resource is, who can harvest it, what a building costs and how a settlement grows.

### Scene editor

The [scene editor](docs/EDITOR.md) uses a project folder, a versioned start scene and a game module. The Island terrain tools and Siege research applications remain independent.

- [x] Create and reopen projects outside the engine repository. Load the same scene in the editor, player and headless runner.
- [x] Register game-defined ECS components, properties and systems from a project's C++ source. Use the same metadata for the inspector and scene files.
- [x] Select, create, rename, duplicate and remove entities. Move, rotate and scale with handles. Add components and tune their values with live controls.
- [x] Save, undo and redo edits. Hot reload a valid scene and project assets. Keep the last working scene on invalid input and warn on conflicting edits.
- [x] Run, pause, step and stop an independent play session. Preserve the editor camera and simulation state across visual edits.
- [x] Run the saved game in a standalone player and test the simulation without graphics.

**First workflow check** — [Headless tests](tests/project.cpp) exercise game registration, scene files, live updates and ECS lifecycle. The [desktop test](tests/editor.cpp) edits with the mouse and keyboard, saves, plays, changes the file externally, recovers from a broken edit and verifies the reopened scene.

**Further authoring tools**

- [x] Add [parent and child transforms](docs/EDITOR.md#assemble-objects), configurable snapping and triangle picking for imported meshes. Verify the [hierarchy](tests/hierarchy.cpp), [ray hits](tests/picking.cpp) and [desktop controls](tests/editor.cpp).
- [x] [Create, copy and switch scenes](docs/EDITOR.md#work-with-scenes) within one project and choose its startup scene. Verify [file handling](tests/scenes.cpp) and [editor interactions](tests/editor.cpp).
- [x] [Hot reload the project surface shader](docs/EDITOR.md#edit-a-surface-shader-during-play) and its includes. Report compile errors and keep the last working pipeline.
- [x] [Export a macOS game](docs/PACKAGING.md) with its game module, scenes, assets and compiled shaders. Verify it can move outside the build tree on a Mac with the Vulkan runtime.

### 11. Character systems

- [x] Build a [fixed-step character controller](docs/CHARACTER.md) with ground contact, slopes, steps and obstacle collision. [Test movement](tests/physics.cpp) without a renderer.
- [x] [Blend idle, walk and run clips](docs/ANIMATION.md) using resolved movement speed. [Verify](tests/character_motion.cpp) that the pose returns to idle when a wall blocks movement.
- [ ] Use the edited terrain heightmap for collision and verify contact across sculpted slopes.
- [ ] Spawn a controllable character at an authored starting spot. Add a third-person camera with obstruction handling.
- [ ] Bind the character to the game rig and add a production run clip. Keep the visual pose independent of simulation collision.

**Exit check** — Walk an animated character across edited terrain, climb a valid slope, stop at a wall and return to editing with the map intact.

### 12. World interaction

- [ ] Add ray and overlap queries with filters for the player, scenery and interactive objects.
- [ ] Support selection, placement previews, validation, creation and removal through simulation commands.

**Exit check** — Target a resource, place an object on clear ground, reject an overlap and remove the object. Run the same commands headlessly.

### 13. Persistent worlds

- [ ] Give each game control of persistent identities and references across saves. Keep ECS handles local to a running world.
- [ ] Version save data, preserve the previous save on failure and test loading, migration and invalid input.

**Exit check** — Save a changed world, start a new process and resume with the same entities, relationships and game progress.

### 14. Large worlds

- [ ] Partition terrain into chunks and stream nearby terrain, vegetation and collision data within measured memory and frame budgets.
- [ ] Add levels of detail, stable placement and persistent edits across chunk boundaries.

**Exit check** — Cross a boundary, leave the area and return. Check seams, collision, retained edits, frame time and resident memory.

### 15. Gameplay infrastructure

- [ ] Map devices to actions and route commands to fixed ticks. Add simulation events and tick-based timers.
- [ ] Extract reusable navigation where game requirements overlap. Keep movement costs and agent decisions game-specific.

**Exit check** — Rebind an action and replay a timed interaction headlessly. Reroute an agent when its path is blocked.

### 16. Audio

- [ ] Add a listener, spatial emitters, attenuation and ambient layers. Trigger sounds from gameplay and animation events.

**Exit check** — Move past an emitter, hear footsteps in sync with movement and verify pause, resume and replay avoid duplicate sounds.

### 17. Multiplayer integration

- [ ] Replicate gameplay state and validate interactions on the authoritative server. Add prediction, reconciliation and tick-indexed history for lag compensation.
- [ ] Test loss, reordering, late commands and reconnects against a headless reference. Preserve the original Siege movement workload for comparisons.

**Exit check** — Two clients contest the same resource under simulated latency. The server resolves the action once and both clients converge on its result.

## Repository direction

| Area | Responsibility |
| --- | --- |
| `engine/` | Portable core, ECS, math, memory, jobs, assets, platform, input, renderer and profiling as needed |
| `engine/simulation/` | Reusable simulation primitives and collision detection |
| `engine/runtime/`, `engine/assets/` | Interactive frame scheduling, asset identity and CPU imports |
| `engine/project/`, `apps/editor/`, `apps/project/` | Project loading, game registration, scene authoring, play sessions and standalone playback |
| `engine/animation/`, `engine/physics/` | CPU skeletal animation and fixed-step rigid bodies |
| `engine/terrain/`, `engine/scene/` | Heightmap operations and portable scene descriptions |
| `engine/tools/`, `engine/renderer/` | In-game UI and debug drawing, rendering and Vulkan integration |
| `networking/` | Reusable UDP transport |
| `games/siege/` | Siege world, tick rules, map geometry, spawning, wire protocol, replication and prediction |
| `games/island/` | Site and resource rules, courier simulation and a separate world file library |
| `games/impact/` | Physics sandbox layout, simulation and collision snapshots |
| `apps/` | Entry points, clocks, user input, views, inspectors, network sessions and benchmarks |
| `assets/`, `third_party/` | Project assets and vendored dependencies |
| `tests/`, `tools/`, `docs/`, `research/` | Verification, tooling, design notes, methods, experiments, datasets and reports |

Create future modules when they have a concrete consumer. The simulation must remain usable by both server and client without linking the renderer.
