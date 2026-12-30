# Renderer benchmarks

Run these from the repository root in PowerShell. The three scenes and six material controls live in `build/benchmarks/`. They are opt-in, local data. Normal builds and tests stay offline.

```powershell
.\build\win\render_bench.exe bistro
.\build\win\render_bench.exe interior
.\build\win\render_bench.exe sponza --view 1
.\build\win\render_bench.exe helmet
```

Right-drag to look around, use WASD to move and Q/E to go down or up. Hold Shift for speed. C cycles the asset's cameras, R resets the current view, and Esc exits. Sponza has six cameras. The Bistro scenes each have one.

## Compare builds

```powershell
.\build\win\render_bench.exe bistro --benchmark --no-validation
.\build\win\render_bench.exe bistro --benchmark --no-validation --no-shadow-culling
.\build\win\render_bench.exe bistro --profile-shadows --no-validation
.\build\win\render_bench.exe sponza --benchmark
.\build\win\render_bench.exe bistro --benchmark --preview .\build\benchmarks\street-new.png
.\build\win\render_bench.exe bistro --benchmark --no-aa
.\build\win\render_bench.exe bistro --benchmark --no-shadows
.\build\win\render_bench.exe interior --studio
```

Use a fresh PNG filename. The default drawable is 1280×720. Use `--size 1920x1080` for a separate higher-resolution series. A timing run fails if a submission is skipped, the drawable size changes, GPU timestamps are unavailable, or another upload occurs after the first frame. `--studio` uses the engine's analytic environment and default lighting setup for material comparisons. A path to a glTF, GLB or cooked model also works in place of a scene name.

The [runner](../tools/render_bench.cpp) freezes the view, submits 30 warmup frames and reports nearest-rank percentiles from 120 Vulkan GPU timestamps. It matches completed timestamps to their submission IDs, then drains any outstanding results after the measured loop. Any PNG readback happens after the timed frames. CPU model loading, first-frame recording and the first GPU submission with transfers are reported separately. The GPU interval can include device-side waits and overlap with another submission. The host presentation call is timed separately. Use the same GPU, driver, build configuration, camera, resolution and switches for comparisons.

Each timing run also reports CPU command recording for the same 120 frames. That work excludes model loading, waiting to reuse a frame slot, acquiring the swapchain image, queue submission and presentation. CPU and GPU percentiles do not add up to a frame rate.

- `--frames-in-flight 1` serializes frame slot reuse. The default is `--frames-in-flight 2`. Both use timeline synchronization. A timestamp taken before event polling and another when the presentation call returns measure application latency. Frame intervals measure the time between successive returns from rendering.
- `--no-validation` omits the application's request for the Khronos API validation layer and debug messenger for this launch. Use it for performance measurements. Keep the default for correctness checks. Always compare runs with the same validation setting.
- `--no-shadow-culling` restores all eligible caster draws to every tile, preserving lighting, filtering and shadow resolution. `--no-shadows` disables shadow rendering and sampling.
- `--profile-shadows` implies `--benchmark`. It adds GPU timestamps before the first tile and after each tile, and reports the submitted geometry, including the alpha-masked subset. The total comes from the outermost timestamps on each frame. It excludes shadow lookups in the main lighting pass. The per-tile readings are intervals between completion markers, so GPU overlap can affect attribution. Use ordinary `--benchmark` for whole-frame comparisons.

## Frame scheduling comparison

Use the same build and camera in each mode. Leave FIFO presentation on. The default uses two slots. One slot runs the same code with serialized slot reuse.

```powershell
foreach ($slots in 1,2) {
    .\build\win\render_bench.exe bistro --benchmark --frames-in-flight $slots --no-validation
    .\build\win\render_bench.exe sponza --benchmark --frames-in-flight $slots --no-validation
    .\build\win\globe.exe --zoom-bench --gpu-timing --frames-in-flight $slots --no-validation
}
```

The Stage 1 measurements used a Windows Release build of the working tree based on `2492708` with MSVC 19.44.35222, an RTX 4070 SUPER and NVIDIA 596.49. Each scene ran in four pairs of separate launches, alternating which mode went first. Each cell below is the median of the four launches' nearest-rank percentiles in milliseconds. The last column is the maximum across all samples. Bistro and Sponza use the first camera, 1280×720, default lighting, spatial AA and shadow culling. The globe uses seed 37 and 1280×800. The first 30 frames are warmup, followed by 120 samples for a fixed view or 510 samples for the zoom.

| Scene | Slots | Frame p50 | p95 | p99 | GPU p50 | Slot wait p50 | Poll to present p95 | Worst frame |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro | 1 | 13.31 | 13.89 | 14.27 | 2.38 | 11.92 | 13.88 | 15.33 |
| Bistro | 2 | 13.33 | 14.08 | 14.65 | 2.91 | 11.70 | 14.08 | 26.72 |
| Sponza | 1 | 13.34 | 13.77 | 13.95 | 3.56 | 12.90 | 13.76 | 15.23 |
| Sponza | 2 | 13.34 | 13.80 | 14.11 | 3.53 | 12.86 | 13.80 | 15.43 |
| Globe | 1 | 13.34 | 13.95 | 14.52 | 4.51 | 11.81 | 13.94 | 25.31 |
| Globe | 2 | 13.34 | 13.89 | 14.28 | 4.64 | 11.82 | 13.88 | 15.53 |

- **Overlap.** The timeline still had a previous submission outstanding at the start of CPU preparation in 3,000 of 3,000 two-slot samples and zero of 3,000 single-slot samples. This verifies that CPU preparation can proceed before previous work completes. A pending submission can be waiting on the display path. GPU occupancy and input-to-photon latency were not measured.
- **Pacing.** Median frame intervals stayed near 13.3 ms. There was no consistent frame-rate improvement. One two-slot Bistro launch had a 4.10 ms median and 25.40 ms p95. Its GPU median varied substantially across launches, as did the single-slot result. The zoom runs reached 5.47 m with zero stalled descents and no intervals above 33 ms in the instrumented series.
- **Long frames.** A separate four-pair zoom series before adding the timeline observation recorded two intervals over 33 ms with one slot and one with two slots. The longest single-slot frame took 40.60 ms, including 38.28 ms streaming. The longest two-slot frame took 37.17 ms, including 35.57 ms waiting for slot reuse. Intermittent hitches remain open.
- **Memory.** A second slot added 31.0 MiB at 1280×720 for both fixed views. The median peak allocation during zoom rose from 405.7 to 474.3 MiB, including streaming buffers. Sponza peaked at 8,863.7 and 8,894.7 MiB respectively during its 4,415 MiB first transfer. These are explicit Vulkan buffer and image allocations, including host-visible staging. Driver internals and swapchain-owned memory are excluded.
- **Images.** The first paired run for each fixed scene also saved a PNG after the timed frames. Both modes matched the existing Bistro and Sponza references byte for byte. Local output is under `build/benchmarks/frames/`. The fixed runs use `*-timing-*`, the zoom measurements use `globe-overlap-*` and the earlier spike series uses `globe-timing-*`.

### Validation and recovery

The synchronization validation runs matched both Bistro cameras (exterior and interior) and Sponza's first camera in both modes. The other five Sponza cameras and seven material views matched the saved references with two slots. The [frame slot test](../tests/frame_slots.cpp) changes an animated pose, camera and streamed mesh across captures and compares decoded pixels between modes. The [recovery test](../tests/frame_recovery.mm) rejects real recordings, checks the upload batch and timeline value on retry, exercises mesh retirement and verifies device loss handling. On Windows it also minimizes, restores and resizes the test window.

Keep correctness runs separate from timing comparisons. To repeat the graphics checks from the repository root with a Vulkan SDK that supports synchronization validation, run the following in PowerShell.

```powershell
$env:VK_LAYER_VALIDATE_SYNC = "1"
ctest --test-dir build\win --output-on-failure -R "^(frame_slots|frame_recovery|instance|material_pixels|battlefield_profile)_test$"
```

### Animated visibility check

The offline battlefield replay is available in the Windows graphics build when Siege is enabled. The networked session targets still require their Unix networking support. Run both configurations against the same generated recording.

```powershell
foreach ($slots in 1,2) {
    .\build\win\battlefield.exe --players 8192 --ticks 240 --seed 2026 --time 2 --fps 120 --scene dusk --camera breach --mode occlusion --benchmark --frames 180 --warmup 24 --frames-in-flight $slots --no-validation
}
```

On the same Windows machine, both captures at `--time 2.5` matched byte for byte. For the 180 samples after warmup, every visible and detailed count matched its CPU reference and every draw count matched between modes. Visible counts ranged from 3,389 to 3,590 and detailed counts from 1,071 to 1,219. Neither mode allocated new Vulkan buffers or images during the measured loop. The 800×450 renderer used 31,433,760 and 55,224,928 live allocation bytes respectively. The local files are `crowd-1.jsonl`, `crowd-2.jsonl` and the corresponding PNGs. This is a correctness check with one launch per mode.

## Get or rebuild the assets

Start with a configured Windows Release build with graphics and tools enabled. From a Visual Studio developer PowerShell, use the following commands.

```powershell
cmake --build build\win --parallel --target asset_tool render_bench asset_viewer
python -B .\tools\benchmark_assets.py
python -B .\tools\benchmark_assets.py --verify
```

The [setup script](../tools/benchmark_assets.py) uses Python 3.9+ and its standard library. It downloads about 4.95 GB, retains the original archives, and uses about 14.5 GiB after conversion. Allow additional space for temporary output. Archive downloads resume in byte ranges and are verified before extraction. Setup checks SHA-256 for both archives, checks the extracted files against their ZIP entries, and checks Git blob IDs for the pinned Khronos sources. `--verify` checks the source data offline. It does not recook scenes. A normal rerun reuses verified downloads and regenerates the derived files.

Use `--only sponza`, `--only bistro` or `--only khronos` for a subset. `--download-only` skips conversion. Only Bistro requires Blender. The [converter](../tools/convert_bistro.py) uses Blender 5.0's native FBX reader in background mode with automatic script execution disabled. Supply `--blender PATH` or `--asset-tool PATH` for other install locations. The asset archives' Falcor scripts are never executed.

## Workloads

| Scene | Draws | Triangles including instances | Images | Material texture sets | GPU textures |
| --- | ---: | ---: | ---: | ---: | ---: |
| Sponza | 405 | 3,747,018 | 72 | 26 | 4,224 MiB |
| Bistro exterior | 1,591 | 2,829,226 | 405 | 132 | 926 MiB |
| Bistro interior | 2,062 | 1,043,077 | 213 | 70 | 488 MiB |

These are measured draw-list counts and imported Vulkan texture allocations on the reference machine. Allow extra memory for geometry, render targets, the environment and staging. The 4K texture set in Sponza is especially large. GPUs without native BC formats expand the compressed maps to RGBA8.

- **Sponza** exercises 4K textures, stone detail, long sightlines, translucent dirt decals and three shadow cascades. The base glTF specifies zero intensity for all 24 lights. The runner uses the included Kloppenheim HDR panorama and a fixed sun. No Sponza add-on packs are needed.
- **Bistro exterior** exercises oblique street textures, railings, cutout vegetation, thin shadows and 132 texture sets. It uses the FBX sun and San Giuseppe Bridge panorama. The runner scales the source sunlight by 1/16,000 and the environment by 0.68 to fit the engine's exposure.
- **Bistro interior** exercises high draw counts, overlapping props, emissive surfaces and the four FBX point lights. The runner scales their intensities by 1/2,200 and adds a weak analytic environment at 0.22. Only the directional sun casts shadows, so this view has no shadow pass.

The engine prefilters a Radiance panorama into an atlas with 256×128 texels per band, with six reflection roughness levels and one diffuse level. It caps bright samples at 16 in linear space during filtering to limit duplicate sunlight. The physical cameras retain their position, yaw, pitch and vertical field of view. The runner raises the Bistro near plane from 1 mm to 5 cm for depth precision. It uses the static FBX pose.

The renderer currently lacks local reflections, glass transmission, refraction and shadows from point lights. Blended primitives sort by bounds center. Overlapping triangles inside a single draw can still disagree with ideal transparency order. The exterior and the interior use the regular FBX releases. The extra wine scene and its nested liquid materials remain available in the original ORCA files.

## Shadow culling results

The renderer tests each ordinary mesh against the light-space bounds of each tile. A mesh behind the camera can still cast a visible shadow. Instance batches retain their full shadow range because the shared mesh alone cannot bound the individual placements and poses.

Windows Release, RTX 4070 SUPER, NVIDIA 596.49, 1280×720, first camera, default lighting and spatial anti-aliasing. For each scene and validation setting, four pairs of independent launches alternated the order of culling on and off. Each entry shows the median of four per-run percentiles, in milliseconds, **full caster list → culling enabled**. Extra tile timestamps were off.

| Scene | Vulkan validation | CPU record p50 | GPU p50 | GPU p95 |
| --- | --- | ---: | ---: | ---: |
| Bistro exterior | Off | 1.364 → 1.092 | 2.907 → 2.265 | 5.218 → 3.975 |
| Sponza | Off | 0.364 → 0.345 | 4.089 → 3.510 | 4.518 → 4.060 |
| Bistro exterior | On | 41.013 → 30.621 | 7.390 → 4.662 | 12.401 → 7.527 |
| Sponza | On | 10.821 → 8.540 | 3.837 → 3.298 | 4.334 → 4.088 |

With validation off, GPU p50 improved by 22% on Bistro and 14% on Sponza. Each of the four paired comparisons improved for each scene. The validation layer adds substantial CPU work here and changes the rate at which the CPU feeds the GPU. Compare within a row. These measurements use a fixed camera and exclude interactive frame pacing and asset streaming.

| Scene | Shadow draws | Shadow triangles | Near tile draws | Middle tile draws | Outer tile draws |
| --- | ---: | ---: | ---: | ---: | ---: |
| Bistro exterior | 4,773 → 2,956 | 8,487,678 → 5,032,477 | 1,591 → 280 | 1,591 → 1,115 | 1,591 → 1,561 |
| Sponza | 1,203 → 789 | 11,216,634 → 8,463,532 | 401 → 107 | 401 → 283 | 401 → 399 |

The near tiles benefit most. The outer maps cover nearly the entire scene. These counts describe submitted triangles before clipping, including geometry repeated in multiple tiles. Sponza's four blended decal draws do not cast shadows.

Three additional paired launches used `--profile-shadows --no-validation`. These are median GPU p50 intervals in milliseconds. Each column is summarized independently, so the three medians need not sum to the total.

| Scene | Near tile | Middle tile | Outer tile | All tiles |
| --- | ---: | ---: | ---: | ---: |
| Bistro exterior | 0.845 → 0.112 | 0.688 → 0.695 | 0.517 → 0.674 | 2.050 → 1.563 |
| Sponza | 1.087 → 0.375 | 0.838 → 0.713 | 0.816 → 0.813 | 2.748 → 2.148 |

Most savings occur in the near tile. Bistro's outer interval was higher with culling in this diagnostic series. Its total across all three tiles improved in every pair, although the third pair was slower on both paths (3.547 → 2.384 ms). These intervals can shift with GPU scheduling. Use the whole-frame comparisons above to judge the net change.

The local logs and PNGs are under `build/benchmarks/shadows/`. See `comparison/` for the validation runs, `comparison-no-validation/` for the performance runs and `profiles/` for per-cascade timings. Each first pair in both timing series matched the original scene PNGs byte for byte. All six Sponza cameras and the Bistro interior also matched their original images. The seven material views in `verified/` matched their full-caster counterparts using the corrected light center. The earlier controls in `build/benchmarks/reference/controls/` predate that correction.

## Original measurements before shadow culling

For this baseline use `--no-shadow-culling` and keep validation enabled.

Windows Release, RTX 4070 SUPER, NVIDIA 596.49, Vulkan validation enabled, 1280×720, first camera, default lighting and spatial anti-aliasing. Each row summarizes three separate process launches. Each GPU column is the median of that percentile across the three runs. The load and first-frame columns are CPU wall times. They exclude window creation and environment baking.

| View | GPU p50 | GPU p95 | GPU p99 | Model load | First render call |
| --- | ---: | ---: | ---: | ---: | ---: |
| Sponza | 3.855 ms | 4.393 ms | 4.687 ms | 4,336 ms | 2,254 ms |
| Bistro exterior | 7.414 ms | 12.586 ms | 13.121 ms | 1,567 ms | 323 ms |
| Bistro interior | 0.827 ms | 4.307 ms | 4.963 ms | 838 ms | 159 ms |

Interior p50 ranged from 0.811 to 3.194 ms. Sponza ranged from 3.818 to 3.859 ms and exterior from 7.413 to 7.436 ms. Use these as local comparison data. The static run does not measure camera movement, streaming or end-to-end frame pacing.

The first Sponza submission uploaded 4,415 MiB. Before preferring cached coherent staging memory, first-frame command recording took 24.84 seconds in a diagnostic run. A repeat with cached staging took 1.80 seconds. With the final lighting and filtering settings, the three runs took 1.75 to 2.25 seconds to record that first frame. Every measured workload uploaded its meshes and textures in one batch.

The converted Bistro exterior glTF and its cooked model produced byte-identical 1280×720 PNGs with `--studio --no-shadows`. Both used the same camera and the original compressed maps. The local captures and timing logs are in `build/benchmarks/reference/`. The two import comparison images are in `build/benchmarks/checks/`.

### Initial Bistro exterior shadow comparison

A separate comparison used the same street camera and rotated the order of the three settings on each of three launches per setting. These are the medians of each percentile across those runs.

| Setting | GPU p50 | GPU p95 | GPU p99 |
| --- | ---: | ---: | ---: |
| Default | 7.159 ms | 11.271 ms | 12.939 ms |
| `--no-aa` | 6.996 ms | 10.899 ms | 11.940 ms |
| `--no-shadows` | 0.786 ms | 1.811 ms | 2.092 ms |

The change from disabling spatial anti-aliasing falls within the observed run-to-run variation. Disabling shadows removes both the three cascade passes and the lighting shader's shadow lookups. The subsequent per-cascade measurements isolate the geometry submitted to each shadow tile.

## Globe zoom check

```powershell
.\build\win\globe.exe --zoom-bench
.\build\win\globe.exe --zoom-bench --gpu-timing --no-validation
```

This separate 1280×800 test runs a 540-frame zoom in and out with seed 37 by default. Use `--seed N` for other worlds. The camera advances in real time, so the exact frame at a particular altitude can vary. The default benchmark collects CPU timing without adding GPU queries. `--gpu-timing` adds a timestamp pair. The validation switch also works for interactive flight.

The report covers 510 measured frame intervals. It gives the slowest frame's camera distance, shadow pass count, streaming, slot wait, image acquisition, upload and graphics recording, submission and presentation. The optional GPU result for this iteration is matched by submission ID. The separate reused-slot GPU reading is for the earlier work whose slot the CPU waited to reuse. See the [scheduling comparison](#frame-scheduling-comparison) for the paired runs.

Earlier single-frame runs reached about 5.47 m with zero stalled descent frames. Intermittent spikes remain. One CPU-only run without validation measured a 40.17 ms frame with 39.65 ms waiting on the previous submission and 0.03 ms of terrain streaming. A different frame in that run spent 34.99 ms streaming. See `build/benchmarks/shadows/zoom-cpu-3.txt`. These observations do not establish that either delay was caused by shadows.

## Material checks

For models that fit a single shadow map, the runner centers that map on the model bounds. This keeps small models such as the flight helmet within the light projection. The engine's default center remains (0, 2, 0). The presets for Sponza and Bistro keep their original light projections.

```powershell
.\build\win\asset_viewer.exe .\build\benchmarks\Khronos\FlightHelmet\glTF\FlightHelmet.gltf
.\build\win\render_bench.exe mirror
.\build\win\render_bench.exe spheres --view 2
```

| Scene argument | Model | Inspect |
| --- | --- | --- |
| `helmet` | FlightHelmet | Layered materials, leather, metal, and the current opaque fallback for the lenses |
| `boombox` | BoomBox | Small-scale geometry, emissive maps and packed material channels |
| `spheres` | MetalRoughSpheres | Dielectric and metallic response across roughness values |
| `normals` | NormalTangentTest | Normal maps and tangent reconstruction |
| `mirror` | NormalTangentMirrorTest | Mirrored UVs and tangent handedness |
| `uv` | TextureCoordinateTest | UV orientation and wrapping |

For `spheres`, use C or `--view 1` through `--view 3`. The first two cameras clip at the midpoint between the back-to-back grids, showing the silver and gold sides separately. The third shows both. Other models without cameras are framed from the projected bounds.

## Provenance and conversion

- [Intel Sponza 2022 base scene](https://www.intel.com/content/www/us/en/developer/topic-technology/graphics-research/samples.html), Frank Meinl and Anton Kaplanyan, Intel Sample Library. The source archive is `downloads/main_sponza.zip`. Setup extracts the glTF, binary buffer, referenced textures, panorama and credits. `Intel/main_sponza/credits_license.txt` includes a personal and educational use notice with limited commercial uses followed by CC BY 4.0 text. Review that notice before publishing or shipping any derivatives.
- [Amazon Lumberyard Bistro](https://developer.nvidia.com/orca/amazon-lumberyard-bistro), Amazon Lumberyard, Open Research Content Archive, July 2017, v5.2. [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). See `ORCA/Bistro_v5_2/README.txt` and `LICENSE.txt` for credits, including the HDR panorama. Blender 5.0.1 exported slightly different counts from ORCA's published 2,832,120 exterior and 1,046,609 interior triangles. Measurements above use the actual exported geometry.
- [Khronos glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/6927e3f720516e33929f0361d564a2c075f4b3d2/Models). Each local model has its own README and license. Ed Mackey, Analytical Graphics, Inc., created MetalRoughSpheres (2017) and NormalTangentMirrorTest (2018), licensed CC BY 4.0. The other four model payloads carry CC0 notices. Retain the accompanying metadata credits.

Bistro conversion preserves the original compressed DDS mip chains through [MSFT_texture_dds](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Vendor/MSFT_texture_dds/README.md). The converter reverses tangent handedness for DirectX normal maps, uses the packed green and blue channels for roughness and metalness, and assigns masks to cutouts. Every red block endpoint in the 201 packed textures is zero. Binding that channel as glTF occlusion would remove all ambient light. The converter leaves occlusion unset. Original files stay unchanged.
