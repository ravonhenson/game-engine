# Milestone 3 · Gatehouse material study

![Gatehouse with five reference materials](results/gatehouse-m3/full.png)

The proposed visual direction is stylized medieval architecture with physically based materials. Warm limestone and ochre trim define the silhouette. Vermilion pennants and gold markings stand out against the masonry. The five spheres show matte porcelain, copper, brushed gold, polished steel and blue glaze, from left to right. The gatehouse is an original procedural test asset. Regenerate it with `python3 tools/gatehouse.py`.

## Repeat the comparison

Run from the repository root with Metal access. Leave both windows visible and at their original sizes.

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=ON
cmake --build build/release -j
ctest --test-dir build/release --output-on-failure
python3 -B tools/profile_gatehouse.py
python3 tools/profile_playground.py
```

The first script writes images and a report under `build/release/gatehouse-captures/` and saves frame records to `build/release/gatehouse.log`. The second repeats the [Orrery experiment](PROFILING.md). Both use the same instrumented renderer. Raw GPU timestamp intervals include all render passes.

## Gatehouse results

Apple M5, MoltenVK 1.4.2, Release, validation enabled, FIFO, 1760×1100. Each variant uses a fixed camera and exposure of 1.0, 60 warm-up frames and 240 timed frames. PNG transfer and encoding happen after measurement. The scene has 12 draw items rendered in the shadow and color passes, followed by a full-screen resolve. No tracked device allocations occurred in the measured loops. No validation errors were reported.

| Fixed-exposure capture | GPU P50 (ms) | GPU P99 (ms) | Frame P99 (ms) |
| --- | ---: | ---: | ---: |
| [Full shading](results/gatehouse-m3/full.png) | 4.041 | 4.262 | 8.708 |
| [All spheres matte](results/gatehouse-m3/matte.png) | 4.040 | 4.239 | 8.620 |
| [No directional shadows](results/gatehouse-m3/no-shadows.png) | 3.784 | 3.884 | 8.649 |
| [Zero environment intensity](results/gatehouse-m3/no-environment.png) | 4.056 | 4.265 | 8.672 |
| [Stone normal and occlusion effects off](results/gatehouse-m3/flat-stone.png) | 3.744 | 4.365 | 8.674 |

[Run metadata and image digests](results/gatehouse-m3/report.json). These are short visual comparisons. Zeroing the environment changes the lighting while retaining shader work. Disabling shadows skips caster draws and filtering but still clears the depth target. Timing differences are descriptive, with one run per variant.

## Cost on the existing Orrery workload

The same camera animation, 90 draw items, 2200×1440 resolution and four-run protocol were used for both milestones. Frame times come from baseline runs and GPU times from profiled runs.

| Renderer | GPU P50 | GPU P99 | Frame P99 | Live tracked device memory |
| --- | ---: | ---: | ---: | ---: |
| [Milestone 2](results/orrery-m2.json) | 1.478 ms | 2.099 ms | 8.789 ms | 13.59 MiB |
| [Milestone 3](results/orrery-m3.json) | 4.286 ms | 5.662 ms | 8.915 ms | 55.08 MiB |

The GPU spent about 2.81 ms more per median frame. FIFO pacing hides much of that cost in wall time. The FP16 color buffer and shadow map account for most of the extra memory. These results describe a graphics workload only.

## Rendering and asset constraints in the original comparison

For the current importer and renderer, see the [asset guide](../docs/ASSETS.md) and [Sponza and Bistro measurements](../docs/RENDER_BENCHMARKS.md).

1. A 2048² directional depth map covers a fixed 26-unit square around the courtyard. The forward shader performs a 3×3 depth comparison filter. Cascades and moving coverage remain future work.
2. The forward pass writes linear RGBA16F. Direct lighting uses Cook–Torrance with GGX, Smith masking and Fresnel–Schlick. A procedural HDR panorama is filtered at startup into six specular roughness bands and one cosine-weighted diffuse band. Specular IBL uses a fitted BRDF approximation. Reflections come from this environment and omit local geometry.
3. A full-screen pass applies fixed exposure and a fitted ACES filmic curve. The swapchain converts linear output to sRGB. The optional capture path requires a transfer-capable BGRA8 sRGB swapchain.
4. The glTF material path supports opaque first-mesh primitives with positions, normals and UV0. It reads external base color, normal, metallic-roughness and occlusion images. Use opaque RGB data maps. Missing tangents use a derivative-based frame. Node transforms, embedded images, texture transforms, secondary UVs, alpha modes and custom sampler settings are outside this subset.
