# Breach crowd rendering

The [Windows scheduling comparison](../docs/RENDER_BENCHMARKS.md#animated-visibility-check) runs the offline replay with one and two frames in flight. It checks changing visibility and detail counts against each sample's CPU reference. Offline playback and benchmarking can build without the live networking targets.

The replay viewer opens at [Cinder Gate at dusk](#cinder-gate-at-dusk). The original study below uses `--scene classic`, which is still the default for the profiling script and the live UDP viewer.

At 1600 × 900 on an Apple M5, direct instancing drew **8,192 animated soldiers in 49 draw calls** including the environment, shadows and fullscreen pass. The same overhead view with one draw per soldier required 16,429 calls. Frame time at p99 fell from **16.55 to 8.70 ms**. Direct instancing remains the default.

[Gate capture](results/battlefield-m5/gate.png) · [Overview capture](results/battlefield-m5/overview.png) · [Run summaries](results/battlefield-m5/report.json) · [5,400 frame samples](results/battlefield-m5/frames.jsonl.gz)

![Both armies in view in a recorded 8,192-player breach](results/battlefield-m5/overview.png)

## Scaling with both armies in view

![Frame, GPU and CPU preparation time at p99 by population](results/battlefield-m5/scaling.svg)

All times are milliseconds. The overview keeps every soldier in the camera frustum using the animated 75-triangle mesh. The two team materials each need one main draw and one shadow draw. The other 45 calls draw the environment twice and resolve the frame.

| Soldiers | CPU prep p99 | GPU p50 | GPU p99 | Frame p99 | Snapshots MiB | Instance buffers KiB | Device total MiB |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 256 | 1.29 | 2.39 | 3.58 | 8.70 | 0.71 | 76.1 | 36.63 |
| 512 | 1.33 | 2.48 | 3.33 | 8.70 | 1.41 | 88.1 | 36.64 |
| 1,024 | 1.39 | 3.04 | 3.53 | 8.71 | 2.82 | 112.1 | 36.67 |
| 2,048 | 1.37 | 4.55 | 6.27 | 8.81 | 5.65 | 160.1 | 36.71 |
| 4,096 | 1.48 | 5.56 | 6.81 | 8.74 | 11.30 | 256.1 | 36.81 |
| 8,192 | 1.69 | 5.88 | 6.33 | 8.70 | 22.59 | 448.1 | 36.99 |

**CPU preparation** sums replay sampling, instance preparation including any previous visibility readback, and command recording for each frame before taking percentiles. For 8,192 soldiers those scopes had medians of 0.13, 0.19 and 0.67 ms. The report also separates fence waits, image acquisition, submission and presentation. **GPU** covers the command buffer between pipeline timestamps, including shadows, compute when enabled, and resolve. **Frame** spans event polling through the return from rendering, including waits. CPU and GPU work overlap. FIFO presentation kept median frame time near 8.33 ms across this sweep.

**Snapshots** count the CPU payload of 241 full states, including tick zero. **Device total** covers tracked Vulkan buffer and image allocations, including the five instance buffers. It excludes swapchain storage, driver internals and the CPU heap. The 8,192-soldier case used 256 KiB for transforms and indices into the shared animation data, 128 KiB reserved for the visibility and shadow lists, 64 KiB reserved for the pose table, and two small argument and bounds buffers. No measured run allocated additional Vulkan memory after warm-up.

## Drawing the same 8,192-player recording

Counts are medians. A visible soldier passed the main pass visibility tests and may still lose the depth test. Near soldiers use the 630-triangle mesh within 20 m of the camera. Every soldier casts a shadow using the far mesh. The GPU variants issue indirect calls even for empty batches.

| Camera | Mode | Visible | Near | Draws | CPU prep p99 | GPU p99 | Frame p99 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Overview | individual | 8,192 | 0 | 16,429 | 8.18 | 7.32 | 16.55 |
| Overview | instanced | 8,192 | 0 | 49 | 1.69 | 6.33 | 8.70 |
| Overview | indirect | 8,192 | 0 | 49 | 1.75 | 6.60 | 8.73 |
| Overview | gpu | 8,192 | 0 | 51 | 1.59 | 6.26 | 8.77 |
| Overview | occlusion | 8,192 | 0 | 51 | 1.57 | 6.40 | 8.76 |
| Gate | individual | 4,879 | 1,381 | 13,116 | 6.24 | 5.90 | 13.03 |
| Gate | instanced | 4,879 | 1,381 | 51 | 1.59 | 6.11 | 8.78 |
| Gate | indirect | 4,879 | 1,381 | 51 | 1.62 | 6.16 | 8.84 |
| Gate | gpu | 4,879 | 1,381 | 51 | 1.43 | 6.15 | 8.83 |
| Gate | occlusion | 3,215 | 1,183 | 51 | 1.58 | 6.25 | 8.64 |

The largest gain came from batching. At the gate the wall test reduced the median visible count by 34%, but GPU p99 rose slightly. The small frame-time differences among the four batched modes are difficult to separate from pacing and run variation. These short tests support using the simplest batched path. They say little about larger material sets or other GPUs.

The [renderer](../engine/renderer/README.md#instanced-draws) shares transforms, materials and skinning across all five modes. The individual baseline retains material grouping and changes draw granularity in both main and shadow passes. Indirect mode changes the main pass to CPU-built indirect commands. GPU mode moves frustum tests, detail selection and index compaction to compute. Occlusion adds conservative projection against two solid wall rectangles. This experiment covers a known wall with an open breach. It does not handle arbitrary occluding geometry.

## Replay and correctness

The [viewer](../apps/battlefield/playback.cpp) runs the [same replay reader](../games/siege/replay.cpp) as the headless runner, checks every tick, and stores the full 60 Hz player array before measuring. It linearly interpolates adjacent positions, estimates facing from nearby ticks and offsets each soldier's animation phase. A shared table of 64 poses covers walking and idle motion with ten joints. The original benchmarks used one rigid influence per vertex. The [current renderer](../docs/ANIMATION.md) blends up to four weights, so those historical timings do not measure the current shader. The viewer limits snapshot storage to 512 MiB.

- CPU and GPU frustum paths agreed on every measured visible and near count. Each submission received the complete player array. The camera only changes rendering. The 25 ms multiplayer latency question remains open.
- Linux and macOS verified the same 8,192-player, 240-tick checksum of `11996162437181235753`. The earlier 720-tick recording still verifies as `2890438845040811698`.
- At 2.5 s the individual, direct and CPU-indirect captures matched byte for byte. Across three repeated captures at each of 2.5, 2.508333 and 3.25 s, direct instancing was repeatable. Both compute variants differed from direct by zero to four pixels per 1,440,000-pixel frame. This is consistent with atomic compaction changing draw order at depth ties. Use the default path for image comparisons.

### Live presentation and benchmark checks

`Recording::sample` smooths facing using up to four future ticks available in an offline replay. For live data, [battlefield::interpolate](../apps/battlefield/playback.h) derives position and facing from just the two supplied snapshots. Pass an interpolation fraction from 0 to 1. Gaps, changed IDs, wrong output sizes and invalid fractions leave the previous frame intact. The [headless tests](../tests/playback.cpp) cover both paths.

Since Milestone 5.5 the benchmark recomputes visibility and near counts on the CPU after the timed loop, including the wall test for occlusion. The [runner](../tools/profile_battlefield.py) checks each frame against these counts. CPU paths must match exactly. GPU paths allow a difference of one soldier at a floating-point boundary. The archived Milestone 5 measurements predate the `reference_visible` and `reference_detailed` fields.

## Reproduce

Run on macOS with the [graphics prerequisites](../README.md#macos-graphics-build) and Python 3.9+. Keep the original window size and avoid concurrent GPU workloads. Assets are checked in. Regenerate them with `python3 tools/battlefield.py`.

```sh
cmake -S . -B build/release -DENGINE_BUILD_GRAPHICS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/release -j
ctest --test-dir build/release --output-on-failure
python3 tools/profile_battlefield.py
./build/release/battlefield --replay build/release/replays/8192.trace --scene classic --camera gate --time 2.5
```

The [runner](../tools/profile_battlefield.py) writes recordings to `build/release/replays/` and the chart, report and gzip-compressed JSON lines to `build/release/battlefield-m5/`. Each line holds one launch's configuration and measured frames. The report records commands, hardware, compiler, executable and trace digests, run order and pooled nearest-rank percentiles.

Each case uses seed 2026, a four-second recording, 24 warm-up frames and 180 measured frames. Sampling starts at 2 s and advances by 1/120 s regardless of wall time. The archived runner used a final unmeasured submission. The current runner collects outstanding timestamps and counts by submission ID after the loop. The second pass reverses case order, giving 360 frames per point. The archived runs used AppleClang 21, MoltenVK 1.4.2, Vulkan validation, a single frame in flight and FIFO presentation. The sweep stops at Siege's current population limit. It establishes no saturation point.

## Cinder Gate at dusk

![The attackers approach Cinder Gate at 2.5 seconds](results/cinder-gate/breach.png)

The `breach` camera faces the defenders' keep from behind the red army. The [new environment](../tools/cinder_gate.py) preserves the eight-meter opening and both opaque wall rectangles. The [surface shader](../apps/battlefield/shaders/dusk.frag) shades masonry, armor and cloth in bands with cool shadows and warm firelight. The [sky](../apps/battlefield/shaders/dusk_resolve.frag) and four flame meshes use replay time, so pausing and seeking work across the whole scene. The flames cast shadows from the sun. Their local light uses a falloff calculation without additional shadow maps.

Player IDs select footmen, guards or standard-bearers within each faction. This is cosmetic. All three share the same ten-joint gait. The [mesh test](../tests/infantry.cpp) checks every skinned vertex against the culling sphere for both detail levels and all 64 poses. Tall standards use larger bounds, which can move a soldier across a visibility or detail threshold.

### Matched replay results

**Keep direct instancing.** With 8,192 soldiers in the recording, GPU wall occlusion reduced the median main-pass count by 29.5%. GPU p99 changed by only 0.018 ms and the ordering reversed between runs. Every soldier still cast a shadow. The extra work in the dusk scene raised CPU preparation p99 by 0.35 ms and tracked device memory by 2.10 MiB over classic with direct instancing.

| Soldiers | Scene and submission | Median visible | Draws | CPU prep p99 | GPU p99 | Frame p99 |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 2,048 | Classic instanced | 1,831 | 51 | 1.290 ms | 6.220 ms | 8.696 ms |
| 2,048 | Dusk instanced | 1,831 | 69 | 1.598 ms | 6.220 ms | 8.780 ms |
| 8,192 | Classic instanced | 5,022 | 51 | 1.653 ms | 6.151 ms | 8.755 ms |
| 8,192 | Dusk instanced | 5,023 | 69 | 2.005 ms | 6.263 ms | 8.676 ms |
| 8,192 | Dusk occlusion | 3,539 | 69 | 1.955 ms | 6.280 ms | 8.736 ms |

The [report](results/cinder-gate/report.json) and [1,800 frame samples](results/cinder-gate/frames.jsonl.gz) cover the five cases above followed by the reverse order on an Apple M5 with MoltenVK 1.4.2, Release, 1600 × 900. Both scenes used the same `breach` camera, recording per population, and sampling schedule described above. No tracked Vulkan allocation occurred during measurement. FIFO presentation and the short runs limit conclusions about small differences. These are offline replay timings.

At 2.5 seconds in the 8,192-soldier dusk replay, the direct and CPU-indirect captures matched exactly. GPU occlusion changed one of 1,440,000 decoded pixels against the direct reference. The largest channel difference was 152/255. This single image check cannot rule out errors at other camera positions.

### Reproduce the breach view

The glTF assets are checked in. Run `python3 -B tools/cinder_gate.py` to rebuild the dusk assets. Use the Release build above and repeat the benchmark with `--scene classic` or `--mode occlusion` to compare the same frame sequence. The full gate and overhead sweep also accepts `python3 -B tools/profile_battlefield.py --scene dusk`.

```sh
./build/release/breach --players 8192 --ticks 240 --seed 2026 --record build/cinder.trace
./build/release/battlefield --replay build/cinder.trace --scene dusk --camera breach --time 2.5 --capture build/cinder.png
./build/release/battlefield --replay build/cinder.trace --scene dusk --camera breach --mode instanced --benchmark --time 2 --fps 120 --warmup 24 --frames 180
```
