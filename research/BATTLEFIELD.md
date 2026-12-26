# Breach crowd rendering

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

The [viewer](../apps/battlefield/playback.cpp) runs the [same replay reader](../games/siege/replay.cpp) as the headless runner, checks every tick, and stores the full 60 Hz player array before measuring. It linearly interpolates adjacent positions, estimates facing from nearby ticks and offsets each soldier's animation phase. A shared table of 64 poses covers walking and idle motion with ten joints and one rigid influence per vertex. The viewer limits snapshot storage to 512 MiB.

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
./build/release/battlefield --replay build/release/replays/8192.trace --camera gate --time 2.5
```

The [runner](../tools/profile_battlefield.py) writes recordings to `build/release/replays/` and the chart, report and gzip-compressed JSON lines to `build/release/battlefield-m5/`. Each line holds one launch's configuration and measured frames. The report records commands, hardware, compiler, executable and trace digests, run order and pooled nearest-rank percentiles.

Each case uses seed 2026, a four-second recording, 24 warm-up frames and 180 measured frames. Sampling starts at 2 s and advances by 1/120 s regardless of wall time. The last unmeasured submission retrieves the preceding timestamps and counts. The second pass reverses case order, giving 360 frames per point. The archived runs used AppleClang 21, MoltenVK 1.4.2, Vulkan validation, a single frame in flight and FIFO presentation. The sweep stops at Siege's current population limit. It establishes no saturation point.
