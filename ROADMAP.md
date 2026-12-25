# Castle siege research roadmap

**Research question:** On fixed hardware, what is the largest sustainable player count N at a castle breach with P99 latency strictly below 25 ms?

The breach is a fully relevant encounter. Every player needs the other N−1 players' tick updates. Count N(N−1) logical recipient updates per tick. Encoding, batching and transport may share work. Dropping distant players or silently reducing the update rate changes the workload. Start with one authoritative server process. Distributed simulation is a later comparison.

The two portfolio deliverables are a renderer capable of displaying a dense medieval battlefield and a reproducible netcode study. Measure their ceilings independently before combining them. Combat complexity is secondary to having a repeatable workload.

## Measurement contract

- **Open decision:** Which latency interval gates the 25 ms target? A candidate is server input receipt through publication of the authoritative update, including queueing. Also report tick execution time, remote replication delay, authoritative round trip and input-to-photon latency separately where measurable. Document clock synchronization and uncertainty for cross-host timings.
- Fix the tick rate, replication rate, update semantics, input workload, hardware, network conditions, warm-up, run length and repeat count before comparing results. Define required delivery, loss and missed-tick limits. Report timeouts and growing queues so dropping work cannot improve the score.
- Sweep N, repeat near saturation and report the largest passing and first failing counts with P50/P95/P99, sample counts and run-to-run variation. Check correctness and sustained throughput at each point. A tested bound applies to the stated configuration.
- Separate in-process bots, independent network clients and human players. Record server CPU, memory, bytes per client, aggregate bandwidth, serialization cost, packet loss, jitter and corrections. For graphics, record resolution, CPU/GPU frame times, visible animated units, draw calls and GPU memory.

## Ten milestones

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

- [ ] Implement glTF metallic-roughness materials, sRGB/linear handling, tangent-space normal mapping and ambient occlusion.
- [ ] Implement Cook–Torrance shading with GGX, Smith masking and Fresnel–Schlick. Add HDR targets, tone mapping, environment maps, image-based lighting and directional shadows.
- [ ] Build a reference scene with material spheres and castle assets. Choose the visual direction using that scene.

**Exit check:** Capture material and lighting comparisons at fixed exposure with frame costs and no validation errors.

### 4. Headless fixed-timestep simulation

- [ ] Extend the boundary test into a world with stable player IDs, movement, collisions and a repeatable breach workload.
- [ ] Support seeded agents, input recording, replay checksums and immutable render snapshots. Run paced or as fast as possible.
- [ ] Build a Linux headless runner and verify repeatability on a documented configuration.

**Exit check:** Replaying the same inputs reproduces the recorded state checksums without a graphics process.

### 5. Instanced battlefield rendering

- [ ] Add GPU instancing, material batching, frustum culling, LOD and skeletal animation with shared crowd animation data.
- [ ] Profile indirect draws, GPU-driven visibility and occlusion culling against the simpler baseline.
- [ ] Render recorded simulation snapshots at independently controlled frame rates, interpolating between ticks.

**Exit check:** Publish a crowd scaling curve targeting thousands of visible animated units, with CPU, GPU and memory breakdowns. Rendering visibility never changes network relevance.

### 6. Single-process authoritative networking

- [ ] Build the server, client and independent load generator. Define tick IDs, sequence numbers, input validation and authoritative state publication.
- [ ] Establish a full-relevance reference protocol. Instrument queueing, delivery, prediction, reconciliation and interpolation.
- [ ] Verify convergence and update accounting under controlled delay, jitter and packet loss.

**Exit check:** Every client accounts for every other player's required updates and can compare reconstructed state against a reference trace.

### 7. Dense-scene baseline

- [ ] Freeze the measurement contract, including latency endpoints and the breach scenario. Automate player-count sweeps and repeated trials.
- [ ] Measure simulation-only, replication-only and integrated runs. Verify that load generators have capacity to spare.
- [ ] Archive commands, seeds, revision, hardware, network setup, raw samples and bottleneck analysis under `research/`.

**Exit check:** Another engineer can reproduce the baseline and identify the first saturated resource.

### 8. Rendering and networking experiments

- [ ] Compare shared serialization, quantization, delta snapshots, packet batching, memory layouts and parallel replication individually.
- [ ] Test graphics optimizations against identical replay traces. Track image quality, latency and cost.
- [ ] Compare state accuracy, tail latency and bandwidth with the baseline. Report regressions and negative results.

**Exit check:** Publish before-and-after curves and isolate the contribution of each retained change.

### 9. Playable breach and portfolio demo

- [ ] Build the castle, terrain, opposing crowds, minimal combat and a spectator camera. Add cascaded shadows, fog, dust, debris and post-processing where the measured budget permits.
- [ ] Overlay live player counts, latency percentiles, tick deadlines, bandwidth, visible units and GPU frame time.
- [ ] Package a scripted demonstration, architecture diagrams, a short video and a technical report. Document macOS and Linux workflows and assess native Windows Vulkan support.

**Exit check:** A viewer can follow the breach, see saturation and trace each displayed claim to a reproducible run.

### 10. Distributed simulation research

- [ ] Keep the single-process baseline. Experiment with partitioning, ownership transfer, synchronization and cross-worker replication under full relevance.
- [ ] Compare latency, throughput, correctness, hardware cost and failure behavior at matched workloads.

**Exit check:** Show where distribution helps or hurts, including the overhead of coordination at the breach.

## Repository direction

| Area | Responsibility |
| --- | --- |
| `engine/` | Portable core, math, memory, jobs, assets, platform, input, renderer and profiling as needed |
| `simulation/` | Tick rules, world state, movement and collision |
| `networking/` | Transport, protocol, serialization, replication, prediction and interpolation |
| `game/siege/` | Scenario rules and content |
| `apps/` | Sandbox, server, client and benchmark entry points |
| `assets/`, `third_party/` | Project assets and vendored dependencies |
| `tests/`, `tools/`, `docs/`, `research/` | Verification, tooling, design notes, methods, experiments, datasets and reports |

Create future modules when they have a concrete consumer. The simulation must remain usable by both server and client without linking the renderer.
