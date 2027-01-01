# Renderer benchmarks

Run these from the repository root in PowerShell. The three scenes and six material controls live in `build/benchmarks/`. They are opt-in, local data. Normal builds and tests stay offline.

```powershell
.\build\win\render_bench.exe bistro
.\build\win\render_bench.exe interior
.\build\win\render_bench.exe sponza --view 1
.\build\win\render_bench.exe helmet
```

Right-drag to look around, use WASD to move and Q/E to go down or up. Hold Shift for speed. C cycles the asset's cameras, R resets the current view, L compares clustered and all-lights shading, T switches between spatial and temporal AA, V cycles the [temporal diagnostics](#temporal-rendering-measurements) and Esc exits. Sponza has six cameras. The Bistro scenes each have one.

Use the [flicker regression](#benchmark-flicker-regression) to check standing, turning, moving and stopping across all 16 built-in views. Run `ctest --test-dir build/win -L stability --output-on-failure` for the quick checks, or record a comparison for the offline viewer.

See [reference path tracing measurements](#reference-path-tracing-measurements) for a fixed-camera HDR lighting comparison. See [GPU-driven geometry measurements](#gpu-driven-geometry-measurements) for camera and shadow comparisons against the unculled renderer. For current DDGI results see the [motion and visibility review](#ddgi-motion-and-visibility-review). The [probe ray inspector](#probe-ray-measurements) compares intersections across the full scene without depending on camera visibility.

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

Each timing run also reports CPU preparation and command recording for the same 120 frames. That work excludes model loading, waiting to reuse a frame slot, acquiring the swapchain image, queue submission and presentation. CPU and GPU percentiles do not add up to a frame rate.

- `--frames-in-flight 1` serializes frame slot reuse. The default is `--frames-in-flight 2`. Both use timeline synchronization. A timestamp taken before event polling and another when the presentation call returns measure application latency. Frame intervals measure the time between successive returns from rendering.
- `--no-validation` omits the application's request for the Khronos API validation layer and debug messenger for this launch. Use it for performance measurements. Keep the default for correctness checks. Always compare runs with the same validation setting.
- `--no-shadow-culling` restores all eligible caster draws to every tile, preserving lighting, filtering and shadow resolution. `--no-shadows` disables shadow rendering and sampling.
- `--profile-shadows` implies `--benchmark`. It adds GPU timestamps before the first tile and after each tile, and reports the submitted geometry, including the alpha-masked subset. The total comes from the outermost timestamps on each frame. It excludes shadow lookups in the main lighting pass. The per-tile readings are intervals between completion markers, so GPU overlap can affect attribution. Use ordinary `--benchmark` for whole-frame comparisons.
- `--profile-graph` implies `--benchmark`. It reports the first upload, timing before the first pass, per-pass GPU and CPU times, generated barrier counts, removed passes, resource lifetimes and physical attachment memory. Choose one of the two detailed profiling modes per run.

## Reference path tracing measurements

The [CPU path tracer](../engine/renderer/README.md#reference-path-tracer) and [Vulkan comparison](../tools/path_compare.h) use the same fixed scene. Start with the built-in point-light room. This runs without downloading any models.

```powershell
.\build\win\path_trace.exe bounce --size 256x256 --samples 128 --bounces 6 --grid 2 --compare --checkpoints
```

The program prints a new directory under `build/benchmarks/path/`. Open `reference.png`, `vulkan.png` and `indirect.png` there. To generate an interactive review from a fresh run, use the following commands.

```powershell
$run = "build/benchmarks/path/room-$(Get-Date -Format yyyyMMdd-HHmmss)"
.\build\win\path_trace.exe bounce --size 256x256 --samples 128 --bounces 6 --grid 2 --compare --checkpoints --output $run
python -B tools/path_review.py $run --hdr --output "$run/review.html"
Start-Process "$run/review.html"
```

[The viewer](../tools/path_review.py) runs locally. Drag the divider, swap sides, change the sample checkpoint or inspect a pixel. `--hdr` embeds the floating-point RGB images so exposure can change on both sides together. For the darker Sponza areas try +3 EV. The numbers stay scene-linear. Omit `--hdr` for a smaller report with the same luminance meter. Keep the HTML and run folders in their relative positions. Choose new paths for both the output folder and the HTML file.

### Reading a comparison

- `room` uses a rectangular emissive ceiling panel. `bounce` uses a point light. Both use red and green walls, two blocks, a metal sphere, a ceramic sphere and a black environment. A [benchmark scene](#get-or-rebuild-the-assets), a cooked `.emodel` or a source glTF/GLB can replace the room. Source decoding and PNG previews use the native image library on Windows and macOS. The headless library also works with cooked assets and PFM output alone.
- The offline default jitters camera samples. `--compare` selects the pixel center unless `--grid N` is supplied. For N in 1, 2, 4 or 8, Vulkan draws at N times the width and height. Both paths average the same N×N subpixel centers before tone mapping. Finish on a multiple of N² samples per pixel (spp). Early checkpoints may cover only part of the grid. Spatial and temporal AA are disabled for the raster capture. The drawable must fit the desktop. On the test display, 1536×864 fit and a 2048×1152 request was resized to 2048×1061 and rejected.
- Each run saves `run.txt` with the command, camera, scene counts, timings and material notes, plus cumulative `progress.csv`. `reference.pfm` is the sum of `direct`, `environment` and `indirect`. The PFM files contain 32-bit RGB before exposure with the bottom row first. PNG previews use the same exposure and display curve on both sides. No denoiser runs. `--checkpoints` saves progressive estimates at 1, 4, 16, 64 and subsequent powers of four below the final sample count.
- Vulkan ambient is `vulkan` minus `vulkan-direct`, a second capture of the explicit PBR direct-light view. The earlier Stage 6 measurements used the equivalent environment-off baseline before probes existed. Traced ambient is visible sky plus indirect light. The `unoccluded-sky` control restores blocked first-reflection sky samples and excludes surface bounces. Compare it against Vulkan ambient to distinguish approximate environment shading from missing visibility. The `error` and `ambient-error` images show absolute differences for the entire frame. `comparison.csv` records linear RGB errors and mean luminance over the common fully covered pixels in `comparison-mask`. Transparent layers over an opaque background can still contribute.
- The tracer uses bilinear finest-mip textures, stochastic opacity and ray visibility. It omits baked occlusion. Both paths share the engine's analytic sky or its reduced HDR panorama with solar peaks limited to 16 before filtering. The tracer includes local light shadows and mesh light transport. The original Vulkan baseline used filtered directional shadow maps, unshadowed local lights and approximate image-based lighting. [Optional local shadows](#local-light-shadow-measurements) now isolate visibility. A direct-light discrepancy can include any of these differences.

### Reproduce the high-sample runs

Use a Windows Release build and the [local benchmark data](#get-or-rebuild-the-assets). All comparisons use view 1, exposure 1 and the ordinary benchmark lights. The controlled rooms each have a second run with a different seed.

```powershell
$root = "build/benchmarks/path/study-$(Get-Date -Format yyyyMMdd-HHmmss)"
$tracer = ".\build\win\path_trace.exe"
$common = @("--threads", "12", "--compare", "--checkpoints")
foreach ($name in "room","bounce") {
    & $tracer $name --size 352x352 --grid 1 --samples 2048 --seed 156 --batch 128 --bounces 8 @common --output "$root/$name"
    & $tracer $name --size 352x352 --grid 1 --samples 256 --seed 1 --batch 32 --bounces 8 @common --output "$root/$name-check"
}
foreach ($name in "bistro","sponza","interior") {
    & $tracer $name --size 384x216 --grid 4 --samples 512 --seed 156 --batch 16 --bounces 6 @common --output "$root/$name"
}
& $tracer helmet --size 384x288 --grid 2 --samples 256 --seed 156 --batch 32 --bounces 6 @common --output "$root/helmet"
python -B tools/path_review.py "$root/bistro" "$root/sponza" "$root/interior" "$root/bounce" "$root/room" "$root/helmet" --hdr `
    --independent "$root/room" "$root/room-check" --independent "$root/bounce" "$root/bounce-check" `
    --output "$root/review.html"
Start-Process "$root/review.html"
```

### Independent light transport checks

[Transport tests](../tests/path_transport.cpp) compare numerical estimates against integrals independent of the sampler. A white conductor at roughness one under unit sky converged to 0.306691 at 65,536 spp, versus 1 − ln(2) = 0.306853. A rectangular emitter gave 0.742528 versus area quadrature 0.742536. Oblique GGX plus diffuse gave red 0.656636 versus solid-angle quadrature 0.656583. In the fixture test a light sits 0.02 units from a reflective panel. The point light gave 0.0383185 versus 0.0383711 from quadrature. The spot gave 0.0218369 versus 0.0218400.

The following values are full-frame RGB root mean square errors in scene-linear units. Each row uses seed 1 at 352×352 and compares against an independent 2,048 spp image with seed 156. Both runs use eight indirect bounces. The `--independent REFERENCE PROBE` pairs above reproduce these measurements in the **Convergence** tab. For each probe, keep the scene, camera, exposure, grid and bounce limit fixed. Use fewer samples and a different seed. Without that option the tab reports change within one run and the early images share samples with the final image.

| Room | 1 spp | 4 spp | 16 spp | 64 spp | 256 spp |
| --- | ---: | ---: | ---: | ---: | ---: |
| Area light | 0.33079 | 0.19197 | 0.08737 | 0.03498 | 0.01695 |
| Point light | 0.35171 | 0.19709 | 0.10874 | 0.04728 | 0.02472 |

The high-sample images still contain sampling noise and omit paths beyond the depth limit. [Geometry](../tests/path_geometry.cpp), [material](../tests/path_material.cpp), [snapshot upload](../tests/path_upload.cpp) and [export](../tests/path_tool.py) tests cover traversal, alpha edge ownership, texture decoding, identity, upload rollback and sample continuity across worker and batch changes. Run `ctest --test-dir build/win -R "^path_" --output-on-failure` to include the Vulkan comparison.

### Windows results

The Release working tree based on `29735c6` used MSVC 19.44, an AMD Ryzen 7 3700X (8 cores, 16 threads), an RTX 4070 SUPER and NVIDIA driver 596.49. Vulkan validation and synchronization checks were enabled. The tracer used 12 CPU workers. These are individual offline runs without warmup. During this stage the tracer stopped reading unused emission textures and gained the local light connections described below. The area room, Bistro exterior, Sponza and FlightHelmet timings precede these changes. Repeat captures of their HDR checkpoints and Vulkan images matched byte for byte after the texture change. Load includes source or cooked import. Build includes texture preparation, light distributions and acceleration structures. Trace time sums the rendering batches and excludes Vulkan captures and file writes. Rays include path, light and visibility rays. Some builds and tests ran concurrently, so treat timings as a cost estimate.

| View 1 | Placed triangles | spp | Load s | Build s | Trace s | Million rays |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Area room | 7,972 | 2048 | 0.0004 | 0.0045 | 104.19 | 1288.57 |
| Point room | 7,970 | 2048 | 0.0004 | 0.0044 | 162.00 | 2243.53 |
| Bistro | 2,829,207 | 512 | 1.60 | 8.98 | 211.24 | 304.21 |
| Sponza | 3,746,988 | 512 | 4.51 | 6.82 | 134.89 | 308.95 |
| Interior | 1,043,075 | 512 | 0.56 | 3.97 | 342.75 | 813.55 |
| FlightHelmet | 94,722 | 256 | 1.62 | 0.17 | 2.98 | 38.94 |

Mean scene-linear luminance over the shared foreground follows. Direct, visible sky and bounce are traced components. Open sky is a diagnostic and is never added to the reference.

| View 1 | Pixels | Vulkan | Reference | Direct | Visible sky | Bounce | Open sky | Vulkan ambient |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Area room | 108,900 | 0.22512 | 0.40294 | 0.32577 | 0 | 0.07716 | 0 | 0 |
| Point room | 108,900 | 0.27374 | 0.44239 | 0.26545 | 0 | 0.17694 | 0 | 0 |
| Bistro | 82,937 | 0.07929 | 0.02606 | 0.00871 | 0.00653 | 0.01082 | 0.06914 | 0.07008 |
| Sponza | 82,919 | 0.06384 | 0.01056 | 0.00614 | 0.00219 | 0.00223 | 0.05848 | 0.05795 |
| Interior | 82,944 | 0.07793 | 0.07322 | 0.06036 | 0.00035 | 0.01251 | 0.01086 | 0.01024 |
| FlightHelmet | 13,981 | 0.10087 | 0.09455 | 0.04656 | 0.04479 | 0.00321 | 0.05771 | 0.04858 |

The following linear RGB errors use the same foreground mask. The last two columns compare Vulkan ambient to the indicated reference layer.

| RGB RMSE | Full | Direct | Visible sky + bounce | Open sky |
| --- | ---: | ---: | ---: | ---: |
| Area room | 0.39433 | 0.35832 | 0.09274 | 0 |
| Point room | 0.23228 | 0.03941 | 0.23239 | 0 |
| Bistro | 0.06367 | 0.00741 | 0.06298 | 0.00849 |
| Sponza | 0.06024 | 0.00503 | 0.06017 | 0.00754 |
| Interior | 0.05552 | 0.02622 | 0.05881 | 0.00198 |
| FlightHelmet | 0.06064 | 0.05699 | 0.02314 | 0.02357 |

- **Bistro and Sponza** — In both views Vulkan ambient is close to the mean for unobstructed sky. Geometry blocks 90.5% and 96.2% of the first sky reflection, respectively, by mean luminance. Even after adding bounced light, the traced ambient means are 0.01735 and 0.00443. This points to missing sky visibility in sheltered areas. A uniform exposure reduction would also darken correctly lit surfaces.
- **Point room** — With the sky off, interreflection contributes 40.0% of the traced mean. The smaller direct error includes local shadow differences. In the **area room**, the baseline sees the panel but its light does not reach the other surfaces. The [probe comparison](#diffuse-probe-measurements) measures the change.
- **Interior** — The four imported point lights produce strong reflections off nearby fixtures. The brightest sampled spot on a lamp was about 0.018 scene units from a source in a 250,000-path diagnostic. In two 512 spp renders, adding connections from the lights changed the full-frame RGB RMSE between 256 and 512 spp from 0.05319 to 0.00571. The indirect means were 0.01240 and 0.01251. These are within-run changes with shared samples. Tracing rose from 261.11 s to 342.75 s in these runs. The tracer uses no path contribution clamp or denoiser. Residual noise is visible in the darkest areas.
- **FlightHelmet** — The sky plus bounce mean is close to Vulkan ambient. The remaining error includes sharp highlights, normal-map filtering and the different treatment of baked occlusion. A small mean difference can hide localized errors.

The [renderer guide](../engine/renderer/README.md#scope-of-the-reference) lists the static-scene constraints. The offline tracer and comparison leave real-time lighting behavior unchanged.

## Local light shadow measurements

[Local light shadows](../engine/renderer/README.md#local-light-shadows) run on the regular Vulkan path. Rebuild the shader programs, benchmark, tracer and [GPU test](../tests/local_shadows.cpp) together. The point-room command needs no imported assets. For Bistro use the [cooked interior](#get-or-rebuild-the-assets).

```powershell
cmake --build build/win --target path_trace render_bench local_shadows_test --parallel
.\build\win\path_trace.exe bounce --size 352x352 --grid 1 --samples 2048 --bounces 0 --seed 156 --compare --local-shadows soft --source-radius 0.105 --shadow-samples 48
.\build\win\render_bench.exe interior --light-mode clustered --local-shadows soft --source-radius 0.08 --shadow-samples 48
```

Press **H** to cycle off, hard, PCF and soft in the benchmark. **L** switches between clustered and full-list shading. `--source-radius` overrides the physical radius of each point and spot in world units. It leaves `radius` and `range` unchanged. With a zero source radius the soft filter performs the same visibility test as hard shadows. PCF has an explicit 3 × 3 texel footprint even for a point source.

### Compare against the tracer

```powershell
$run = "build/benchmarks/local-shadows-$(Get-Date -Format yyyyMMdd-HHmmss)"
$env:VK_LAYER_VALIDATE_SYNC = "1"
python -B tools/local_shadow_review.py --bin build/win --output $run
Start-Process "$run/review.html"
```

[The study](../tools/local_shadow_review.py) captures 12 matched views plus seven edge scans. Allow room for a 1536 × 864 drawable. The HTML embeds its images and curves. Choose **Sphere**, drag the divider across the red wall or the bar, then select **Check against tracer**. **Compare error maps** shows the absolute RGB differences using the same display transform. **Inspect edges** magnifies the original pixels. Run `python -B tools/local_shadow_review.py --review $run` to rebuild the report without tracing again.

- The [tracer](../engine/renderer/path/integrator.cpp) samples a sphere's visible solid angle. Shadow rays stop at the near intersection. The Vulkan [filter](../engine/renderer/shaders/local_shadows.glsl) estimates blocker separation from a depth map and projects a disk at that depth. A tap outside the source cone gets one corrected depth lookup. The PBR surface applies the visibility of each sampled direction to its own highlight.
- Use `shadow-comparison.csv`, `primary.pfm`, `vulkan-direct.pfm` and `direct-error.pfm`. These compare visible emission and direct sun and local light on common opaque pixels. Bistro has 44,024 emitting triangles. The original `direct` row in `comparison.csv` also counts their illumination on other surfaces, which would confound the shadow measurement.
- The study checks identical cameras, CPU references and coverage across filters. It recomputes RGB mean absolute error (MAE), root mean square error (RMSE) and peak absolute error from the linear float images. Both cameras use view 1, seed 156, exposure 1, zero indirect bounces and the original Stage 6 subpixel grids. The point room uses 352 × 352, a 1 × 1 grid and 108,900 common pixels. Bistro interior uses 384 × 216, a 4 × 4 grid and 82,944 common pixels. For a point emitter one sample per subpixel suffices for the primary term. For a sphere the tracer uses 2,048 samples per pixel in the room and 512 in Bistro. Vulkan uses 512 texels per face and 48 taps for finite sources. Validation and synchronization checks are on for image comparisons.

| View | Emitter radius | Filter | MAE | RMSE | Peak absolute |
| --- | ---: | --- | ---: | ---: | ---: |
| Point room | 0 | Off | 0.008347 | 0.039409 | 0.4695 |
| Point room | 0 | Hard | 0.000219 | 0.004335 | 0.3706 |
| Point room | 0 | PCF | 0.000445 | 0.004963 | 0.3706 |
| Point room | 0.105 | Off | 0.008594 | 0.038899 | 0.7961 |
| Point room | 0.105 | Hard | 0.001058 | 0.008673 | 0.7961 |
| Point room | 0.105 | Soft | 0.000583 | 0.006525 | 0.7961 |
| Bistro interior | 0 | Off | 0.007512 | 0.026307 | 4.5246 |
| Bistro interior | 0 | Hard | 0.001140 | 0.019837 | 2.7556 |
| Bistro interior | 0 | PCF | 0.001257 | 0.019341 | 2.7566 |
| Bistro interior | 0.08 | Off | 0.009202 | 0.052957 | 8.4091 |
| Bistro interior | 0.08 | Hard | 0.003212 | 0.046363 | 4.3644 |
| Bistro interior | 0.08 | Soft | 0.002582 | 0.025357 | 2.9524 |

For zero-size emitters, hard shadows reduced mean error relative to off by 97.4% in the point room and 84.8% in Bistro. PCF softened the true hard edge and raised mean error in both views. With a finite source, soft filtering reduced mean error relative to hard shadows by 44.9% and 19.6% respectively. Each comparison holds emitter size and falloff fixed. A finite source also changes the highlight and the lighting of nearby fixtures, so comparisons across different source sizes measure a different scene.

The point room's largest remaining error for the spherical source is on the polished highlight. Bistro's brightest error is on the upper-right lamp. In the soft image, the 32 × 27 rectangle starting at (332, 0) in top-left coordinates contains 24.6% of the total absolute RGB error. Choose **Compare error maps** and **Inspect lamp** to see the discrepancy. The raster filter has a single depth layer from the center of each light. It cannot recover a second blocker hidden behind a surface inside an emitter.

### Shadow edge measurements

The [controlled edge test](../tests/local_shadows.cpp) uses a fixed front-facing panel and moves a blocker along the path to the light. Its projected edge stays fixed. Each renderer divides its blocked scanline by its own clear scanline, with the same geometry, emission and attenuation. Width counts the pixels where visibility is between 10% and 90%. The tracer uses one center sample for a point source or 2,048 source samples for a sphere. The GPU uses 48 filter taps.

| Light | Source radius | Falloff radius | Blocker distance from receiver | GPU width | Traced width | Mean visibility error |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Point | 0 | 0 | 50% | 0 px | 0 px | 0.00% |
| Point | 0 | 3 | 50% | 0 px | 0 px | 0.00% |
| Point | 0.11 | 0 | 50% | 6 px | 7 px | 0.48% |
| Point | 0.22 | 0 | 50% | 14 px | 14 px | 0.90% |
| Point | 0.22 | 3 | 50% | 14 px | 14 px | 0.90% |
| Point | 0.22 | 0 | 25% | 4 px | 4 px | 0.48% |
| Spot | 0.22 | 0 | 50% | 14 px | 14 px | 0.75% |

The two zero-size rows check that attenuation alone cannot create a penumbra. The 0.22-unit source also gives the same width at two different falloff radii. Moving the blocker nearer to the receiver reduces the width from 14 to 4 pixels.

### Shadow update and filter cost

The measurements use the Windows Release build on a Ryzen 7 3700X and RTX 4070 SUPER with driver 596.49. Two frame slots, GPU geometry, clustered lights, AA off and API validation off. The benchmark warms up for 30 frames and records 120 without image readback. The 720p numbers are medians of three run percentiles with the order rotated. CPU covers preparation, recording and queue submission. GPU timestamps exclude presentation waits. The separate 800 × 450 graph profile includes additional diagnostics. Its local depth time covers atlas rendering. Geometry selection and sampling in the scene shader are outside that pass.

```powershell
$bench = ".\build\win\render_bench.exe"
$mode = @("interior","--aa","off","--geometry","gpu","--light-mode","clustered","--benchmark","--no-validation")
$rig = @("--lights","4","--overlap","--local-shadows","hard")
& $bench @mode --size 1280x720 --local-shadows off
& $bench @mode --size 1280x720 --local-shadows hard
foreach ($taps in 8,24,48) {
    & $bench @mode --size 1280x720 --local-shadows soft --source-radius 0.08 --shadow-samples $taps
}
foreach ($size in "1280x720","800x450") {
    $timing = @("--size",$size)
    if ($size -eq "800x450") { $timing += "--profile-graph" }
    & $bench @mode @timing @rig
    & $bench @mode @timing @rig --animate-lights
    & $bench @mode @timing @rig --animate-lights --no-shadow-culling
    & $bench @mode @timing @rig --animate-lights --shadow-updates 1
}
```

The four authored point lights fill 24 faces at startup. All four maps are reused after warmup, so the graph removes the local depth pass. Filtering is still per pixel. The [generated rig](../tools/bench_lights.h) contains three point lights and a moving spotlight when animated. Each frame can update all 19 faces. Counts below are the last measured submission.

| Interior, 1280 × 720 | GPU p50 ms | GPU p95 ms | CPU p50 ms | Final faces drawn |
| --- | ---: | ---: | ---: | ---: |
| Authored points, off | 0.516 | 0.928 | 0.325 | 0 |
| Authored points, hard | 0.603 | 0.610 | 0.390 | 0 |
| Authored spheres, 8 taps | 2.082 | 3.493 | 0.498 | 0 |
| Authored spheres, 24 taps | 4.298 | 4.939 | 0.412 | 0 |
| Authored spheres, 48 taps | 6.793 | 6.927 | 0.425 | 0 |
| Generated rig, still | 0.783 | 1.185 | 0.380 | 0 |
| Generated rig, moving | 1.447 | 2.307 | 0.666 | 19 |
| Moving, caster culling off | 3.924 | 3.971 | 0.718 | 19 |
| Moving, one update | 0.752 | 1.602 | 0.503 | 6 |

| Interior, 800 × 450 | Local depth GPU p50 ms | Local depth GPU p95 ms | Final caster draws | Final caster triangles |
| --- | ---: | ---: | ---: | ---: |
| Generated rig, still | No pass | No pass | 0 | 0 |
| Generated rig, moving | 0.527 | 1.258 | 7,627 | 4,127,607 |
| Moving, caster culling off | 3.213 | 6.098 | 39,178 | 19,818,463 |
| Moving, one update | 0.176 | 0.178 | 2,270 | 1,274,689 |

Caster culling cut the final triangle count by 79.2% and the median atlas rendering time by 83.6% in this rig. Restricting the budget to one update reduced work further and left three moving lights unshadowed. The budget counts whole lights. One cube updated all six faces. With 12 overlapping moving lights, 256-texel tiles, two updates, 0.08 m sources and the soft filter, the final frame updated two point lights, deferred ten and used a 16 MiB atlas. The 512-texel runs used a 64 MiB atlas shared by both frame slots.

The benchmarks include the PBR cost of integrating the spherical source. A hard point light and a soft finite light differ in both BRDF integration and visibility. To isolate filter quality, compare the **same** source radius and equal tap budgets, as in the image measurements above. For a static scene with a small GPU budget, use hard shadows on point emitters or reduce the tap count for finite sources.

### Correctness checks

```powershell
ctest --test-dir build/win -R '^(local_shadows_test|path_transport_test|path_tool_test|path_comparison_test|probe_update_rendering_test)$' -V
$check = @("interior","--size","800x450","--aa","off","--geometry","gpu","--light-mode","clustered","--local-shadows","soft","--source-radius","0.08","--shadow-samples","48")
.\build\win\render_bench.exe @check --compare-geometry
.\build\win\render_bench.exe @check --shadow-updates 1 --compare-lights
.\build\win\render_bench.exe @check --shadow-tile 256 --shadow-updates 2 --lights 12 --overlap --compare-lights
```

The [GPU test](../tests/local_shadows.cpp) moves the light and the blocker independently, crosses a cube seam, moves a blocker behind the eye and tests skinning, mask coverage, mesh replacement and three shading styles. It reverses light order, changes importance and checks complete and partial atlas updates. The full-capacity case fills ten cubes and four spot projections. A further point light stays unshadowed. The [transport test](../tests/path_transport.cpp) checks partial visibility with a fixed camera ray and verifies that a blocker entirely inside a spherical source cannot hide its near surface.

Clustered and full-list lighting matched in all 1,440,000 HDR channels for each of the two Bistro comparisons, including the 12-light case. Over four camera pairs the GPU geometry path also matched the reference in all 5,760,000 channels. A one-slot preview using one update per frame and compatibility textures converged to the same PNG bytes as a two-slot preview using four updates per frame and indexed textures. Static comparisons wait for valid maps to accumulate. Interactive frames obey the configured update limit and can show unshadowed lights while maps are pending.

## DDGI motion and visibility review

This review updates the original step 1–7 measurements below. The earlier captures document each implementation at the time it was measured. In particular, they used a fixed cut on movement, one copy of the ray streams per frame slot and an unoccluded environment reflection. Current [application integration](../engine/renderer/README.md#live-probes-in-applications) is opt-in. Run these from a Windows graphics build with the benchmark assets installed.

```powershell
.\build\win\battlefield.exe --play --players 256 --live-probes
.\build\win\globe.exe --shelter --live-probes
.\build\win\globe.exe --seed 37 --walk-cell 304808 --live-probes
```

For the walking camera and the forest controls, see [Distant trees on the globe](#distant-trees-on-the-globe).

### Uninterrupted motion

The point room [motion study](#reproduce-the-motion-study) now writes `continuous.csv` in addition to the four stop-and-settle cases. It warms the volume at the starting pose, then moves on **every** measured update. All three runs use the same light motion and ray rotations. The fixed control keeps 97% history and the forced control requests the old maximum moving-light cut every frame. The adaptive run uses [measured changes](../engine/renderer/README.md#fast-changes).

The percentages give the sum of consecutive mean absolute RGB changes in the visible diffuse bounce image divided by the sum of its mean luminance over 192 updates. They include genuine change in the signal. The test uses a 416×416 view, 8,000 probes, seed 156 and a 160-update warmup.

| Motion | Fixed 97% | Forced 2/3 | Adaptive |
| --- | ---: | ---: | ---: |
| Sun, 24-minute cycle at 60 Hz | 0.473% | 5.726% | 0.473% |
| Point light orbit, 1/32 cell per update | 0.350% | 3.719% | 0.671% |

The sun moves 0.00417° per update. With a mature exponential filter the mean lag is about 32.3 updates or 0.135°. The continuous test keeps full history at this rate. For the moving lamp the finest level retains 15/16. At twice the spacing it retains 31/32. The [GPU regression](../tests/probe_update_rendering.cpp) also exercises a gradual sunrise, large changes, individual joints and a hard switch-off with CPU replay.

The separate [settling tests](#lighting-response) still use large edits. With 512 samples per reference pixel, the filter settled in 17 updates for the lamp, 45 for a repainted emissive wall, 16 for a new blocker and one for switching the lamp off. Fixed history took 124, 157, 120 and 132 updates respectively. The wall test checks a case where a bright surface changes first-hit light beyond the immediate two-cell region.

To measure the animated Siege scene, run the following without timing the synchronous readbacks.

```powershell
foreach ($n in 64,256) {
    $rows = .\build\win\battlefield.exe --players $n --fps 60 --time 2 --warmup 48 --frames 120 --probe-history |
        Where-Object { $_ -match '^(frame,|[0-9]+,)' } | ConvertFrom-Csv
    if ($LASTEXITCODE -ne 0) { throw "Probe history exited with $LASTEXITCODE" }
    $active = ($rows | Measure-Object active -Sum).Sum
    $short = ($rows | Measure-Object short_history -Sum).Sum
    "$n soldiers, {0:P3} short history" -f ($short / $active)
}
```

For the control, link the same Release battlefield objects with the [change detector](../engine/renderer/vulkan/probe_changes.cpp) from `dad26f7` in place of the current one. This isolates the previous all-or-nothing limits and bounds while retaining the same application, grid, shaders and capture code. Active and inactive counts matched at each of the 960 frame and level combinations. Linking the current detector the same way reproduced the standard Release CSVs exactly.

| Soldiers | Active probe-frames | Previous ≤ 2/3 | Current ≤ 2/3 | Current 97% | Reset | Current ≤ 2/3 on two coarsest levels |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64 | 285,460 | 29.769% | 0.728% | 78.899% | 0.002% | 0 |
| 256 | 284,385 | 42.069% | 3.200% | 64.258% | 0.013% | 0 |

The denominator counts each valid or relocated cell once per frame across four 10×6×10 levels. Both short-history columns include resets. Cells recovering from an earlier change can have intermediate weights. The `limited` column in the CSV counts newly applied caps. Counting boxes touched by moving objects gives a different quantity. The [game regression](../tests/battlefield_probes.py) also checks the score and fallback image.

### Animated geometry storage

The Siege run above changes which poses are in use. The original slot cache assigned animated meshes in order of first use and dropped the unused tail. The [current cache](../engine/renderer/vulkan/probe_skin.cpp) orders the same mesh and pose combinations consistently and reuses space in each retired frame slot. The [regression test](../tests/probe_ray_rendering.cpp) changes submission order, drops a pose and brings it back with different joint matrices. Ray hits must match independently posed CPU triangles.

The following pairs use the same live lighting and motion detector. Only the animated geometry cache and its storage sizing changed. The command below records the number of renderer device allocations after warmup and the total live allocation size at the end of the run. This includes scene assets and rendering resources. The probe array estimate below covers a smaller set of buffers.

```powershell
foreach ($n in 64,256) {
    foreach ($slots in 1,2) {
        .\build\win\battlefield.exe --players $n --fps 60 --time 2 --warmup 48 --frames 120 --benchmark --live-probes --no-validation --frames-in-flight $slots |
            Where-Object { $_.StartsWith('{"event":"run"') } | ConvertFrom-Json |
            Select-Object players, frames_in_flight, loop_allocations, device_bytes
        if ($LASTEXITCODE -ne 0) { throw "Benchmark exited with $LASTEXITCODE" }
    }
}
```

| Soldiers | Frame slots | Allocation calls before → after | Device MiB before → after |
| ---: | ---: | ---: | ---: |
| 64 | 1 | 8 → 0 | 64.04 → 63.12 |
| 64 | 2 | 15 → 0 | 90.30 → 88.65 |
| 256 | 1 | 32 → 0 | 74.99 → 66.71 |
| 256 | 2 | 55 → 0 | 112.02 → 95.84 |

All 1,920 rows of history data and the four PNGs at 4.5 seconds matched before and after. With two slots, the mean number of rebuilt mesh hierarchies per frame fell from 24.85 to 13.38 for 64 soldiers and from 50.33 to 36.38 for 256. The device can still need larger allocations for larger scenes or new mesh sizes. These counts are specific to this replay and GPU.

### Siege frame times

The two-slot Siege replay ran at 800×450 on an RTX 4070 SUPER with spatial antialiasing. Use the [animated geometry command](#animated-geometry-storage) with two slots. Omit `--live-probes` for the standard run. The old cache uses the same lighting and change detection as the current live run. Each crowd size ran the three configurations in all six orders, then repeated the series in reverse. Each row pools 1,440 measured frames per configuration, after 48 warmup frames per run. The snapshot checksum, visibility, detail, draw and triangle counts agreed across configurations. Each pair gives the median and 95th percentile in milliseconds. GPU timing covers the whole frame. CPU preparation uses the renderer's `prepare_ms` field.

| Soldiers | GPU standard | GPU live, old cache | GPU live, current cache | CPU prep standard | CPU prep live, current cache |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 64 | 0.142 / 0.143 | 0.999 / 1.218 | 0.949 / 1.111 | 0.011 / 0.020 | 0.115 / 0.175 |
| 256 | 0.173 / 0.174 | 1.344 / 1.434 | 1.303 / 1.412 | 0.015 / 0.024 | 0.295 / 0.427 |

These timings include the cost of shading and updating 2,400 probes in the live runs. The 60 Hz setting determines the simulation times sampled from the replay. GPU frequency and presentation waits can vary between runs. With 256 soldiers live probes added 1.13 ms to the median GPU frame time. The animation cache reduced the 95th percentile for CPU preparation from 1.107 to 0.427 ms.

One of the 24 current live runs, five of the 24 old-cache runs and none of the standard runs showed alternating short and long frame-slot waits. In the affected current run with 64 soldiers, alternating CPU wall times had medians of 1.04 and 25.61 ms. The long frames spent a median 25.24 ms waiting on the slot fence. Pairs of submissions still took a median 26.69 ms. The benchmark measures CPU calls and GPU timestamps. Measuring actual display intervals would require presentation timestamps.

### Reflections and feedback

The [feedback study](#probe-feedback-measurements) still compares first-hit lighting with feedback under identical camera and grid conditions. Both now attenuate reflected sky by the directional fraction of probe rays escaping to the environment. Rough surfaces can also receive a broad scene reflection. `probe-reflections.csv` separates sky and surfaces on the same opaque mask, using the path tracer's environment contribution minus its diffuse sky response for the reflected sky reference.

The table uses mean absolute error in scene-linear RGB. Each row uses the same CPU reference for all columns. The two **old** columns use the original feedback-enabled captures. The new on and off columns both have sky visibility enabled. Runs use 240 measured updates, seed 156 and the six scene settings in the feedback section.

| Scene | Old full | Full off | Full on | Bounce off | Bounce on | Old specular | Specular on |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Sponza | 0.012214 | 0.002485 | 0.002248 | 0.000889 | 0.000559 | 0.011415 | 0.000513 |
| Bistro exterior | 0.013776 | 0.006740 | 0.008653 | 0.003247 | 0.002751 | 0.006178 | 0.001131 |
| Bistro interior | 0.012496 | 0.012053 | 0.012273 | 0.004315 | 0.004202 | 0.004075 | 0.003278 |
| Helmet | 0.017071 | 0.016028 | 0.015972 | 0.001266 | 0.001145 | 0.008344 | 0.007556 |
| Point room | 0.038912 | 0.083107 | 0.034217 | 0.062286 | 0.014345 | 0.021935 | 0.015383 |
| Panel room | 0.042747 | 0.086040 | 0.038451 | 0.062655 | 0.012781 | 0.021596 | 0.015085 |

Feedback reduces diffuse bounce error in all six scenes. It improves the full image in four. Bistro exterior still gets 28.4% worse with feedback and interior gets 1.8% worse. Errors in different lighting components can offset one another. In Sponza, mean total reflected luminance changed from 11.39× to 0.63× the reference. The new result still misses light, particularly from sharp scene reflections. The [scene reflections priority](RENDERER_ROADMAP.md#3-scene-reflections) remains open.

### One-spacing sky test

Run the [placement comparison](#reproduce-the-placement-comparison) with `--probe-states`. It saves `probe-reference-distant-sky.pfm`, a matching PNG and `probe-sky-distance.csv`. In the viewer choose **Sky**, then **Classified / Skip one spacing** or **Path traced / Skip one spacing**. **Reflections** also has a **Reflected sky only** comparison. The extra path-traced layer starts both sky visibility queries one grid spacing from each camera-visible receiver. A farther intersection on the same ray still blocks sky. The environment and BSDF sampling strategies retain their MIS weights. A copy of the random stream leaves the ordinary image and its paths unchanged. The sky control was closest to the probes in Sponza (0.001951 versus 0.002000) and Helmet (0.022882 versus 0.023046).

At Bistro exterior, 384×216, 256 samples per pixel, 6 bounces and resolution 32, there were 82,937 common opaque pixels. Mean diffuse sky luminance measured 0.005560 in the ordinary reference, 0.010528 in the classified volume and 0.013383 when ignoring the first 6.09648 world units. The classified probes received 1.89× the ordinary reference. Removing nearby blockers in the tracer **overshot the probes by 27.1%**. RGB MAE against the probes improved from 0.00534 to 0.00482. In luminance 35,389 pixels moved closer and 37,946 moved farther away. In HDR mode the viewer checks the error against the saved linear images and counts which pixels got closer or farther away.

Nearby blockers explain part of the excess. The correlation between the extra luminance from skipping nearby blockers and the excess in the probes was 0.751. As a diagnostic, multiplying each probe sky pixel by the ratio of ordinary to distance-limited traced luminance lowered RGB MAE to about 0.0017. The ratio is clamped to [0, 1] and set to 1 where the denominator is at most 1e-7. This calculation uses the reference itself and cannot predict how well a screen-space approximation would work. Since removing one spacing of blockers did not reproduce the probe lighting, screen-space ambient occlusion remains deferred.

### Probe storage and tracing

[Shared scratch buffers](../engine/renderer/README.md#accumulation-and-lifetime) cut the steady active array footprint with two slots from `17,632 × cells + 32` to `11,744 × cells + 32` bytes. For the 9,044-cell Sponza grid that is 152.08 → 101.29 MiB. This excludes acceleration structures, allocator padding, retained capacity, material tables and optional readback. History still has two volumes. Each slot retains its own placement buffer.

The classified Sponza run had 6,200 valid, 565 relocated and 2,279 inactive cells. Ordinary updates now issue 432,960 primary rays instead of 578,816, a 25.2% reduction. `primary_rays` is derived from the dispatch policy and delayed placement counts. It excludes classification and shadow rays. The survey continues on all cells so disabled probes can recover. Explicit diagnostic captures still record all 578,816 primary rays. Use the steady rows in `live-timing.csv` for performance comparisons.

### Camera focus comparison

The [motion study](#reproduce-the-motion-study) defaults to `--probe-focus surface`. It traces one center ray at the initial pose and projects the focus that far along the current view direction throughout the route. A fixed depth avoids jumping between nearby railings and distant walls. If that ray misses it uses the camera control, which centers each out-of-bounds coordinate on the subject. To repeat the comparison, run the same commands in a new output directory with `--probe-focus camera` added to the tracer arguments. Applications can select their own focus with `ProbeGrid::around`.

Each measurement uses full-image scene-linear RGB mean absolute error against the **same** saved 256 or 512 sample per pixel reference for that pose. The camera and projected runs had identical uniform renders, matching poses, optics, seed, spacing and cell counts. Both focus modes ran for 192 updates. The initial paired comparison used 16 samples per pixel for preview images (4 for FlightHelmet) and the saved high-sample references for scoring. Replaying projected focus with the full reference counts reproduced all 22 CPU images and all 378 GPU route images byte for byte. The 278 large-edit images and 139 settled targets also matched the original HDR captures. Some replays overlapped other tasks, so use these for image comparisons only.

| Zoom at update 96 | Uniform | Camera focus | Projected focus | Finest level, camera → projected |
| --- | ---: | ---: | ---: | ---: |
| Sponza | 0.0027878 | 0.0036301 | 0.0029457 | 0.0% → 2.0% |
| Bistro exterior | 0.0107231 | 0.0155995 | 0.0088356 | 4.0% → 62.2% |
| Bistro interior | 0.0083368 | 0.0085985 | 0.0071601 | 0.0% → 4.1% |
| FlightHelmet | 0.0041354 | 0.0044121 | 0.0044172 | 0.0% → 0.9% |
| Point room | 0.0445423 | 0.0460164 | 0.0453927 | 0.0% → 0.2% |
| Panel room | 0.0417499 | 0.0452918 | 0.0428895 | 0.0% → 0.2% |

The last column estimates the share of the frame dominated by the finest level using a green channel above 0.506 in the linear level map. Across the start, zoom and cut in six scenes, projecting the focus improved **13 of 18** views relative to camera focus. It beat uniform in 4 of 18. The camera control beat uniform in none with the current reflection model. Projection helped both Bistro views most. It still covered very little of the rooms at the smallest spacing. Uniform remains useful for a bounded scene.

## Diffuse probe measurements

[DDGI step 1](../engine/renderer/README.md#diffuse-probe-lighting) uses the existing CPU path tracer to fill a static volume. Vulkan evaluates the eight-corner lookup in the scene pass. The comparison and the ordinary game path both work without hardware ray tracing. [GPU probe tracing](#probe-ray-measurements) is available separately. For GPU lighting and temporal blending, use the [live comparison](#live-probe-measurements).

### Quick comparison

From the repository root in PowerShell, use a new directory for each run. This pair uses the built-in rooms and needs no asset downloads.

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake --build build\win --parallel --target path_trace'
$study = "build/benchmarks/probes/check-$(Get-Date -Format yyyyMMdd-HHmmss)"
foreach ($scene in "bounce","room") {
    .\build\win\path_trace.exe $scene --probes --size 256x256 --grid 2 --samples 128 --probe-resolution 16 --bounces 6 --output "$study/$scene"
}
python -B tools/probe_review.py "$study/bounce" "$study/room" --hdr --output "$study/review.html"
Start-Process "$study/review.html"
```

[The review page](../tools/probe_review.py) compares **GI off**, **GI on** and **Path traced**. In the realistic view, select **Diffuse total** to judge lighting separately from local shadows and scene reflections omitted by that baseline. Choose **Bounce** to see light transferred from the walls. **Emitters** isolates the panel's direct diffuse contribution. **Coverage** shows pixels without a visible neighbor in red. The **Toon** and **Zine** tabs show actual resolved Vulkan frames. The error table always describes the realistic shader. Use the exposure slider for dark interiors. Exposure has no effect on the measurements.

- `--probes` implies `--compare`. The default is one pass of 64 spherical directions at **every** probe. The CPU estimator also samples secondary paths, emitters and connections from local lights with visibility rays. `--probe-passes N` repeats the offline fill with new rotations. This measures sampling noise without the live 0.97 temporal history.
- `--probe-resolution N` controls the longest grid axis, from 2 through 64, default 10. The other counts follow the scene bounds. The outermost centers enclose the geometry. Memory scales with the product of the counts. Each center uses 2,912 bytes on CPU and another 2,912 bytes in shared GPU data, plus temporary staging. Captures through step 4 used 2,880 bytes per center. [Placement](#probe-state-measurements) and [adaptive history](#probe-motion-measurements) each added 16 bytes. The buffer must fit the device storage range.
- `--samples` controls camera samples per pixel independently. `--grid` controls the camera subpixel lattice. As for the [original comparison](#reading-a-comparison), the enlarged drawable must fit the desktop. Supply the same camera, exposure and lighting to both paths. `--probe-frames N` optionally records warmed GPU timings.
- Keep the output folders with the HTML. The generator uses Python's standard library. With `--hdr`, it embeds lossless PFM values for exposure adjustment and pixel inspection. Without it the viewer uses smaller PNG previews. The two stylized views always use PNGs after their own resolves.

### Reading the probe captures

`probe-comparison.csv` reports mean absolute error (MAE), root mean square error (RMSE), maximum absolute error and mean luminance on common opaque pixels. Values are scene-linear. Each metric has separate `_off` and `_on` rows. `probe-coverage.csv` measures the same mask. The original `comparison.csv` remains the Stage 6 baseline.

- `vulkan`, `probe-on-beauty` and `reference` are the three full images. `probe-{off,on,reference}-{primary,sky,bounce,emitters,specular}` split the first visible surface. `primary` includes visible glow and direct highlights. `diffuse` is sky plus bounce plus emitter light. `probe-error-{off,on}` measures absolute diffuse error. Primary lighting must match across modes. Specular now includes [blocked sky and rough surface lighting](#reflections-and-feedback).
- `probe-{toon,zine}-{off,on}.png` are display captures at drawable resolution. `probe-coverage` encodes coverage, visible neighbors and weight. `run.txt` includes camera, grid origin, spacing, dimensions, bytes, primary rays per pass and CPU fill time. The tracer never samples the test volume to generate its reference.
- `tests/probe_volume_test.cpp` checks energy against independent integration over a square. The emissive result was 0.32559 versus 0.32645 from quadrature. A rough conductor illuminated from the probe position gave 0.27155 versus 0.26806. The thin-wall test returned 1.94 on the lit side and zero behind the wall. [Pixel parity](../tests/probe_rendering.cpp) covers blocked, exterior and interpolated samples. [Tool tests](../tests/path_tool.py) also check colored light transfer and the review outputs.

### Checking the optional hardware requirement

On the test machine, the Khronos Profiles layer hid all 12 advertised ray-tracing, ray-query, acceleration-structure and related micromap extensions from Vulkan. `vulkaninfo` still listed `VK_KHR_swapchain`. The clustered light, frame slot, probe rendering and probe comparison tests passed in that environment. At the step 1 checkpoint all 35 engine and sandbox shader modules passed `spirv-val` for Vulkan 1.3. None declared a ray tracing or ray query capability. The physical device was an RTX 4070 SUPER. A GPU without RT hardware remains untested.

### One pass with 64 rays per probe

Windows Release, Visual Studio 2022, Ryzen 7 3700X and RTX 4070 SUPER, driver 596.49. Vulkan synchronization validation was enabled. The room references use 416×416, 512 spp, camera grid 2 and eight indirect bounces. The imported assets use 256 spp and six indirect bounces. Flight Helmet uses 384×288 with grid 2. The other three use 384×216 with grid 4. All use view 1, seed 156 and exposure 1. The reference and the probe estimator use independent sampling sequences. MiB measures one volume. With 12 workers the first CPU fills took 0.31 to 0.75 seconds across the six scenes. The comparison measures a fixed snapshot. These times vary with system load.

| Scene | Probe counts | MiB | Primary rays | Diffuse MAE off | Diffuse MAE on | MAE reduction | Diffuse RMSE on | Full-image MAE off → on |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Point room | 20×20×20 | 21.97 | 512,000 | 0.142866 | 0.020925 | 85.4% | 0.048309 | 0.163933 → 0.041908 |
| Panel room | 20×20×20 | 21.97 | 512,000 | 0.145849 | 0.028991 | 80.1% | 0.238138 | 0.167462 → 0.043709 |
| Bistro | 31×11×32 | 29.97 | 698,368 | 0.045999 | 0.007649 | 83.4% | 0.013720 | 0.052845 → 0.014352 |
| Sponza | 28×17×19 | 24.84 | 578,816 | 0.044049 | 0.001627 | 96.3% | 0.002902 | 0.055264 → 0.012418 |
| Bistro interior | 20×11×24 | 14.50 | 337,920 | 0.005397 | 0.003226 | 40.2% | 0.007571 | 0.013835 → 0.012194 |
| Flight Helmet | 18×32×18 | 28.48 | 663,552 | 0.003214 | 0.002858 | 11.1% | 0.008550 | 0.017447 → 0.017453 |

Use the diffuse columns to assess the lookup. The full-image comparison includes other errors that can cancel or reinforce the diffuse discrepancy. Direct and reflected specular stayed bit-identical between the Vulkan captures in these runs.

- **Room lighting.** The point room has zero sky and no emissive mesh. Mean bounce luminance rose from zero to 0.15751. The reference was 0.15394. In the panel room, direct diffuse illumination from the panel reached 0.08253 versus a reference of 0.08737, and bounced light reached 0.06895 versus 0.06754. The sharp peak near the panel still gives a large RMSE. A finite grid cannot reconstruct the exact panel shape or its specular reflection. The metal sphere also shows why scene reflections are a separate priority. The point lamp still shines through direct blockers in Vulkan.
- **Imported scenes.** Sponza's mean diffuse sky term fell from 0.04617 to 0.00191, near the reference of 0.00165. Its original real-time reflected specular term was 0.01178 versus 0.00103. In Bistro the diffuse sky term is still too high at 0.01034 versus 0.00556. The interior also shows excess bounce light around bright fixtures.
- **Grid spacing.** Flight Helmet is sensitive to spacing. At 14×24×14 centers, diffuse MAE fell from 0.003214 to 0.003152. Taking 16 passes at the same spacing reached 0.002888. One pass at 18×32×18 reached 0.002858, while 26×48×26 needed 89.12 MiB for 0.002676. These are scene-dependent results. The 32-center run still slightly increases full-image MAE.
- **Sampling and placement.** One pass of 64 rays can produce bright or dark spots, especially next to small, intense sources. A probe surrounded by solid geometry can supply an incorrect estimate even when the receiver is inside the grid. The current fit adds exterior centers. The [live update](#live-probe-measurements) adds temporal accumulation. The [probe state comparison](#probe-state-measurements) isolates placement. The [motion study](#probe-motion-measurements) checks recovery and scrolling.

### Holding grid spacing fixed

Each high-sample room run takes 64 offline passes, or 4,096 directions per probe. Both use the same 8,000 centers and 512 spp camera reference as their single-pass counterpart.

| Scene | Diffuse MAE, 64 rays → 4,096 rays | Bounce MAE | Emitter MAE | CPU fill, 4,096 rays |
| --- | ---: | ---: | ---: | ---: |
| Point room | 0.020925 → 0.013328 | 0.020925 → 0.013328 | 0 → 0 | 23.745 s |
| Panel room | 0.028991 → 0.022331 | 0.016648 → 0.008355 | 0.017708 → 0.017334 | 16.105 s |

Reference layers, masks and GI-off captures were byte-identical across the paired room runs. Increasing the sample count removes much of the wall mottling. The panel room's bounce error roughly halves, while the direct diffuse emitter error changes little. More sampling alone cannot repair the spatial error near the panel or restore missing reflections and direct shadows.

### Reproducing the probe study

Use the [local assets](#get-or-rebuild-the-assets) and the build command above. The two additional room runs hold all camera settings and the grid fixed and increase only the offline pass count. To repeat the Flight Helmet spacing test, change `--probe-resolution` to 24 or 48, and set `--probe-passes 16` for the additional 24-center run. Give each run a new output path.

```powershell
$study = "build/benchmarks/probes/study-$(Get-Date -Format yyyyMMdd-HHmmss)"
$tracer = ".\build\win\path_trace.exe"
$common = @("--probes", "--threads", "12", "--seed", "156")
foreach ($scene in "bounce","room") {
    foreach ($passes in 1,64) {
        & $tracer $scene @common --size 416x416 --grid 2 --samples 512 --batch 32 --bounces 8 --probe-resolution 20 --probe-passes $passes --output "$study/$scene-$passes"
    }
}
foreach ($scene in "bistro","sponza","interior") {
    $resolution = @{bistro=32; sponza=28; interior=24}[$scene]
    & $tracer $scene @common --size 384x216 --grid 4 --samples 256 --bounces 6 --probe-resolution $resolution --output "$study/$scene"
}
& $tracer helmet @common --size 384x288 --grid 2 --samples 256 --bounces 6 --probe-resolution 32 --output "$study/helmet"
python -B tools/probe_review.py "$study/bounce-1" "$study/room-1" "$study/bistro" "$study/sponza" "$study/interior" "$study/helmet" "$study/bounce-64" "$study/room-64" --hdr --output "$study/review.html"
Start-Process "$study/review.html"
```

### GPU lookup time

The timing run uses a 1280×720 drawable, clustered forward shading and graph GPU timestamps. It disables validation, temporal and spatial AA. After 24 warm-up pairs, `--probe-frames 240` alternates GI off then GI on for 240 pairs. The two frame slots retain stable bindings. Each row in `probe-timing.csv` belongs to a completed submission. The tool rejects a missing timestamp, a gap in submissions or a timed upload. All 960 measured submissions in the two runs below had zero upload bytes.

| Scene | Scene pass off, ms | Scene pass on, ms | Paired change, ms | GPU frame off, ms | GPU frame on, ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Point room | 0.229 / 1.583 | 1.550 / 2.817 | 1.137 / 1.805 | 1.137 / 1.954 | 1.787 / 3.190 |
| Bistro | 0.806 / 0.842 | 1.147 / 1.251 | 0.342 / 0.413 | 3.945 / 4.151 | 4.297 / 4.574 |

Each entry gives median / p95. Compute the paired change from each adjacent pair of scene timestamps before taking percentiles. These are GPU measurements of a resident volume. They exclude the offline CPU fill, initial upload and all future live probe updates. The very light point-room workload showed substantial timing drift and periodic spikes with GI both off and on. In a repeat the paired median was again 1.137 ms, with a p95 of 1.555 ms. GPU graphics clocks sampled during the repeat varied from 210 to 2,565 MHz. The point-room numbers describe this run on a variable-clock desktop. Use the same scene and check clocks when comparing changes.

```powershell
$timing = "build/benchmarks/probes/timing-$(Get-Date -Format yyyyMMdd-HHmmss)"
.\build\win\path_trace.exe bounce --probes --size 640x360 --grid 2 --samples 4 --seed 156 --bounces 8 --probe-resolution 20 --probe-frames 240 --no-validation --output "$timing/bounce"
.\build\win\path_trace.exe bistro --probes --size 320x180 --grid 4 --samples 16 --seed 156 --bounces 6 --probe-resolution 32 --probe-frames 240 --no-validation --output "$timing/bistro"
```

## Probe ray measurements

[DDGI step 2](../engine/renderer/README.md#gpu-probe-rays) tests first intersections. The GPU traces 64 rays from every probe, including probes outside or inside geometry. The CPU tracer replays the exact captured directions. The point cloud in the [offline inspector](../tools/probe_ray_review.py) comes from those hit distances. Lighting still uses the existing raster path and any fixed probe snapshot.

### Reproduce a comparison

Run from the repository root with a graphics build. The rooms require no downloads. A renderer without ray queries exits this benchmark with code 77 before creating a run directory. The [static probe comparison](#diffuse-probe-measurements) still works on that path.

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake --build build\win --parallel --target path_trace'
$study = "build/benchmarks/probe-rays/check-$(Get-Date -Format yyyyMMdd-HHmmss)"
foreach ($scene in "room","bounce") {
    .\build\win\path_trace.exe $scene --size 416x416 --probe-rays --probe-resolution 20 --threads 12 --seed 156 --probe-frames 240 --no-validation --output "$study/$scene"
    if ($LASTEXITCODE -ne 0) { throw "Probe comparison exited with $LASTEXITCODE" }
}
python -B tools/probe_ray_review.py "$study/room" "$study/bounce" --output "$study/review.html"
Start-Process "$study/review.html"
```

For the imported assets use `--size 320x180` and the longest axis from the table below as `--probe-resolution`. Supply each new run directory to the Python tool before `--output`. Review files embed the measurements and use the browser's gzip decoder. The supplementary CSV links point to the original directories. Both commands refuse to overwrite a previous result.

- Drag to orbit, scroll to zoom, Shift-drag to pan. Use the sliders or pick an endpoint. Choose **GPU** or **CPU replay**. **Front faces** filters out surfaces facing away from the viewer in the point cloud. All 64 selected rays remain available. Dashed sky segments are shortened for display.
- At the initial panel-room view (probe 4,210, ray 18), switch to **Point light room**. The same ray hits the ceiling. Matching grids, seeds and passes retain the selection. In **Bistro** choose **Largest gap** to see the two endpoints of the masked-surface outlier. **Differences** colors the flagged points. Use the filter and **Next** to isolate a specific field.
- The first frame returns hits and directions. `--ray-pass N` selects the rotation, starting at zero. `--probe-frames N` adds 24 warm-up frames and N timed frames, each with a new rotation and no readback. Omit `--no-validation` for correctness testing. Use a separate run for `--probes`, which measures lookup and lighting.
- `ray-comparison.csv`, `ray-errors.csv`, `ray-draws.csv` and `ray-timing.csv` contain metrics, per-ray flags, source identities and submission timings. `run.txt` includes the command. The little-endian files `gpu-rays.bin` and `cpu-rays.bin` use the [48-byte record](../engine/renderer/include/engine/probe_rays.h) (`<ffffIIIIffII` in Python). `directions.bin` uses three floats per ray. Index by `64 * probe + lane`.

### Traversal results

Windows Release, Ryzen 7 3700X, GeForce RTX 4070 SUPER, driver 596.49. Seed 156, pass 0, 12 CPU workers, view 1. Imported scenes retain their usual texture encoding. Across **3,302,656 rays** there were **zero hit versus sky disagreements** and zero visibility mask mismatches. The CPU and GPU agreed on 1,760,359 hits and 1,542,297 sky misses. All 64 directions at each probe were also checked against the independent CPU rotation. The maximum vector difference was 1.19e-6. Reconstructing GPU hits from their source vertices and barycentric weights agreed with the ray endpoints to within 3.46e-5 world units.

The [report](../tools/probe_ray_compare.h) flags distance discrepancies above `0.00002 × max(1, CPU distance)`, normal or barycentric component differences above 0.00002, and any differences in identities, face orientation or masks. Coordinates are comparable only on the same draw and triangle. **Ties** count differing draw or triangle IDs within the depth tolerance. **Flagged** counts each ray once. The categories can overlap. Max Δ includes different surfaces.

| Scene | Grid | Rays | Hits | Flagged | Ties | Distance | Barycentric | Max Δ distance |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Panel room | 20×20×20 | 512,000 | 381,983 | 2,560 | 2,534 | 0 | 26 | 4.47e-6 |
| Point room | 20×20×20 | 512,000 | 381,983 | 2,560 | 2,534 | 0 | 26 | 4.47e-6 |
| Flight Helmet | 18×32×18 | 663,552 | 277,056 | 71 | 0 | 0 | 71 | 2.82e-6 |
| Sponza | 28×17×19 | 578,816 | 399,503 | 1,343 | 1 | 4 | 1,338 | 8.24e-2 |
| Bistro | 31×11×32 | 698,368 | 196,818 | 1,469 | 90 | 48 | 1,323 | 6.12e+0 |
| Bistro interior | 20×11×24 | 337,920 | 123,016 | 471 | 233 | 46 | 196 | 2.58e-4 |

An independent pass over the binaries reproduced all 8,474 flagged records. Of the 98 distance discrepancies, five exceeded 0.1% of grid spacing. The validation captures and the timing captures had byte-identical directions, hits and error rows.

- In each room all 2,534 ties came from coincident box bottoms and floor surfaces. Both tracers returned the same depth within tolerance, but they can choose different IDs and normals there. The panel adds one placement and two triangles. Exactly 7,837 of the 512,000 rays changed in each backend. All changed from the ceiling to the panel in front of it. A point light has no mesh.
- In Bistro, probe 6,105 lane 49 reached draw 77 at 56.3623 on the GPU and 50.2458 on the CPU. The nearer triangle uses an opacity mask. The four Sponza outliers crossed stochastic blend thresholds. At the reported GPU triangle coordinates, CPU opacity was within 0.0007 of each decision threshold.
- Repeat with `--ray-decode-alpha` to expand BC3 base maps for masked and blended draws using the CPU decoder before upload. The CPU hit files and directions stayed identical. This removed the Bistro outlier and all four original Sponza depth flags. One different Sponza ray crossed its threshold. Max Δ fell to 0.0016251 in Bistro and 0.015377 in Sponza. The interior retained 46 distance flags. This control changes the texture path and uses more memory. The main table retains the original compressed assets.

### Probe ray timings

GPU timestamps in ms. The first build includes BLAS and TLAS construction. Copy is the first diagnostic GPU transfer, excluding CPU waits, replay and file output. The trace columns cover the 240 warmed passes only. Both frame slots reused the hierarchy and surface data without asset uploads, descriptor updates or readbacks. BLAS size sums the individual storage requirements. Hit memory is per slot and excludes captured directions, hierarchy storage and scratch.

| Scene | Meshes / objects | Placed triangles | BLAS MiB | Hits MiB | First build | Copy | Trace median | Trace p95 | Trace max |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Panel room | 3 / 10 | 7,972 | 0.28 | 23.44 | 0.258 | 2.321 | 0.052 | 1.065 | 1.304 |
| Point room | 3 / 9 | 7,970 | 0.28 | 23.44 | 0.261 | 2.499 | 0.052 | 1.027 | 1.199 |
| Flight Helmet | 6 / 6 | 94,722 | 6.34 | 30.38 | 0.564 | 3.007 | 0.104 | 1.158 | 1.398 |
| Sponza | 405 / 405 | 3,746,988 | 251.09 | 26.50 | 9.243 | 2.798 | 0.250 | 0.267 | 0.304 |
| Bistro | 1,591 / 1,591 | 2,829,207 | 191.86 | 31.97 | 9.215 | 3.165 | 0.340 | 0.407 | 0.757 |
| Bistro interior | 2,062 / 2,062 | 1,043,075 | 71.49 | 15.47 | 3.928 | 1.532 | 0.135 | 0.215 | 0.800 |

The light scenes showed substantial timing variation. In 360-frame repeats the panel room measured 0.139 / 1.796 ms at 416×416 and 0.137 / 1.678 ms at 960×960 (median / p95). Flight Helmet measured 0.216 / 2.165 ms at 320×180 and 0.246 / 2.136 ms at 1280×720. The room's first 60 steady frames had a median near 0.053 ms. Later groups were slower. Graphics clocks sampled during these processes varied from 210 to 2,565 MHz. Sampling included asset loading and CPU replay, so it cannot establish the cause of a particular spike. At 1280×720 the Sponza, Bistro and interior trace medians were 0.264, 0.358 and 0.158 ms. Every repeat retained the same binary records. These timings cover traversal alone. [Live update costs](#gpu-update-costs) include hit lighting and blending.

### Additional checks

- A 41×41×41 room grid with `--ray-pass 71` traced 4,410,944 rays across 68,921 groups. The split dispatch had zero hit/sky and distance flags.
- [CPU checks](../tests/probe_ray_reference.cpp) cover analytic distances, masks, worker determinism and replay input validation. [GPU checks](../tests/probe_ray_rendering.cpp) cover alpha, mirrored and sheared transforms, rigid and skinned placements, edits during flight, handle reuse and identical raster HDR with tracing toggled. [Recovery](../tests/frame_recovery.mm) rejects a real recording and verifies the retry in both slot configurations. The [export test](../tests/probe_ray_tool.py) unpacks the inspector data and checks both binary records byte for byte.
- With all 12 advertised RT-related extensions hidden by Vulkan Profiles, a requested ray renderer opened on the ordinary path. It rejected an explicit trace and successfully drew without one. The command-line tool returned 77. Fixed probes, clustered lights, slot and recovery tests passed. All 37 shader modules passed `spirv-val`. Only the optional probe shaders use physical buffer addresses, and only the ray shader declares ray queries. Physical non-RT hardware, macOS and Linux remain untested.

## Live probe measurements

[DDGI step 3](../engine/renderer/README.md#live-probe-lighting) lights first hits, samples the sky on misses and blends light and distance moments on the GPU. The same frame uses the result for diffuse shading. The [comparison](../tools/probe_update_compare.h) separates the effect of temporal filtering from the error against a full path-traced reference.

### Reproduce the live study

Run in PowerShell from the repository root. The first two entries use built-in scenes. For the full study, [prepare the other scenes](#get-or-rebuild-the-assets) first. Keep the generated directories together. Both tools require fresh output paths.

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake --build build\win --parallel --target path_trace'
$study = "build/benchmarks/probe-lighting/check-$(Get-Date -Format yyyyMMdd-HHmmss)"
$cases = @(
    "bounce 20 416x416 2 512 8 32"
    "room 20 416x416 2 512 8 32"
    "helmet 32 384x288 2 256 6 16"
    "sponza 28 384x216 4 256 6 16"
    "bistro 32 384x216 4 256 6 16"
    "interior 24 384x216 4 256 6 16"
)
$runs = @()
foreach ($case in $cases) {
    $scene, $resolution, $size, $grid, $spp, $depth, $batch = $case.Split(" ")
    .\build\win\path_trace.exe $scene --live-probes --view 1 --size $size --samples $spp --bounces $depth --batch $batch --seed 156 --exposure 1 --threads 12 --grid $grid --probe-resolution $resolution --probe-frames 240 --no-validation --output "$study/$scene"
    if ($LASTEXITCODE -ne 0) { throw "Live study exited with $LASTEXITCODE" }
    $runs += "$study/$scene"
}
python -B tools/probe_review.py @runs --hdr --output "$study/review.html"
if ($LASTEXITCODE -ne 0) { throw "Review generation failed" }
Start-Process "$study/review.html"
```

- `--live-probes` preserves the step 3 control with feedback disabled. Use [the paired study](#probe-feedback-measurements) to enable feedback. Both require Vulkan ray queries. On unsupported devices the tool exits with 77 before creating a run directory. The [CPU-filled comparison](#diffuse-probe-measurements) and ordinary rendering still work. Omit `--no-validation` for correctness runs.
- The [viewer](../tools/probe_review.py) starts with **First update / Accumulated** and **Diffuse total**. Inspect the walls and blocks in the point room. Then choose **Accumulated / Path traced**. In the panel room switch between **Emitters** and **Bounce** to see where light is missing. **Auto** lifts dark layers on both sides equally using the reference mean. **Reset** restores the recorded exposure. Values in the table and pixel readout stay linear.
- `--probe-frames N` selects timed updates, default 120. Two diagnostic rotations precede 24 warm-up frames. One last capture follows the N timed frames. At N = 240 the final image represents update 267. Every update rotates 64 directions per probe. The first observation has full weight. All later ones retain 97% of the previous light and both distance moments.
- The [comparison pass](../tools/probe_compare.h) checks that rendering from the first and last snapshots reproduces each live HDR image exactly. It uses the snapshots to isolate the contributions and capture the toon and zine variants without changing the sampling pattern. Keep `--hdr` for exact pixel values and exposure controls. Omitting it creates a smaller preview page.

### Image differences

Windows Release on an RTX 4070 SUPER, driver 596.49. View 1, seed 156. The numbers below are mean absolute RGB differences to the CPU camera reference on common opaque pixels. **Off** uses the existing diffuse environment. **First** and **Live** use the first and final GPU volumes. The reduction column compares accumulated diffuse error to off. `probe-comparison.csv` stores the corresponding `_off`, `_cold` and `_on` rows. The table uses realistic shading.

| Scene | Diffuse off | First | Live | Reduction | Full off | First | Live |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Point room | 0.142866 | 0.072584 | 0.062286 | 56.4% | 0.163933 | 0.095540 | 0.087053 |
| Panel room | 0.145849 | 0.088711 | 0.068635 | 52.9% | 0.167462 | 0.107265 | 0.090100 |
| Flight Helmet | 0.003214 | 0.002838 | 0.002394 | 25.5% | 0.017447 | 0.017324 | 0.017013 |
| Sponza | 0.044049 | 0.001534 | 0.001063 | 97.6% | 0.055264 | 0.011587 | 0.011571 |
| Bistro | 0.045999 | 0.005557 | 0.005070 | 89.0% | 0.052845 | 0.011293 | 0.010623 |
| Bistro interior | 0.005397 | 0.006960 | 0.004317 | 20.0% | 0.013835 | 0.013396 | 0.012262 |

The 96 reference and baseline PFM files checked against [step 1](#diffuse-probe-measurements) matched byte for byte. An independent pass through the saved pixels and masks reproduced all 126 error rows. Direct and specular images were identical with probes off, at the first update and after accumulation. The first rotation alone increased diffuse error in Bistro interior. Accumulation reduced it by 38.0% relative to that first rotation. Results depend on the grid, lighting and view.

**First-hit limits.** The point room receives one reflection of direct light. The panel room receives direct diffuse illumination from visible emissive geometry. The live panel's emitter error fell from 0.05399 to 0.01908, but its bounce term remained black. That room contains neither sunlight nor punctual lights. Light reflected from the walls after hitting the panel appears with [last-frame feedback](#probe-feedback-measurements). [Probe placement](#probe-state-measurements) is measured separately. Direct local shadows at the camera, reflected scene geometry and a dedicated area-light estimator remain separate work.

### GPU update costs

GPU timestamps in ms over 240 warmed updates per scene. Trace, light and blend show individual medians. Total is computed per submission before taking percentiles, excluding scene shading. There were no hierarchy rebuilds, material writes, descriptor updates, asset transfers or diagnostic readbacks in the timed updates. The original MiB column covers two slots of hit, direction and radiance buffers plus both probe volumes. Current runs [share those buffers](#probe-storage-and-tracing). It excludes acceleration structures, materials, allocator overhead and optional readbacks.

| Scene | Grid | Rays/update | MiB | Trace | Light | Blend | Total median | p95 | Max |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Point room | 20×20×20 | 512,000 | 133.8 | 0.058 | 0.071 | 0.176 | 0.305 | 1.335 | 1.945 |
| Panel room | 20×20×20 | 512,000 | 133.8 | 0.123 | 0.137 | 0.498 | 0.771 | 1.479 | 2.120 |
| Flight Helmet | 18×32×18 | 663,552 | 173.4 | 0.243 | 0.885 | 0.624 | 1.788 | 2.599 | 3.569 |
| Sponza | 28×17×19 | 578,816 | 151.2 | 0.187 | 0.903 | 0.199 | 1.309 | 2.078 | 2.388 |
| Bistro | 31×11×32 | 698,368 | 182.5 | 0.261 | 0.591 | 0.227 | 1.126 | 1.701 | 2.195 |
| Bistro interior | 20×11×24 | 337,920 | 88.3 | 0.136 | 0.345 | 0.252 | 0.780 | 1.256 | 1.549 |

These are static-scene costs. Timing varied between runs. For example, the point room's median was 1.092 ms before the grazing-angle adjustment and 0.305 ms in the final run. The trace shader did not change, yet its median also moved from 0.125 to 0.058 ms. The measurements do not establish a speedup from that adjustment. Every eligible light is considered at a hit, including lights outside the camera frustum. Additional lights and animated geometry can change the cost. `live-timing.csv` records every submission, phase, rotation and GPU time. `live-memory.csv` lists logical buffer sizes. The viewer plots only the steady frames. Hover over the trace or use the arrow keys to inspect individual spikes.

### Checking lighting independently of blending

1. The CPU tracer used the exact GPU directions for the first two rotations of every scene. All **6,605,312** hit or sky decisions agreed. The CPU independently intersects geometry and evaluates materials and visibility. `live-replay.csv` reports sky, reflected and emitted radiance separately. `live-worst.csv` gives the worst nonzero error per term and rotation with probe, lane, GPU draw, triangle, distances and RGB values.
2. CPU convolution then used the GPU observations and, for rotation two, the preceding GPU volume. This isolates filtering even when a ray hit differs. All **63,163,296** scalar comparisons passed. The largest scaled difference was 1.95e-5 with a threshold of 1e-4. Scale is the larger of the absolute CPU value and a floor of 1 for radiance, grid spacing for distance or squared spacing for the second moment.
3. The largest reflected-light mean absolute error over both rotations was 0.000147 in Bistro. The largest first-rotation difference there was 0.2794 on the [known opacity outlier](#traversal-results), probe 6,105 lane 49. The second rotation had a 0.4503 difference at probe 6,621 lane 14 with equal recorded hit depths. Separate [opacity controls](#opacity-and-visibility-controls) isolate that case. Imported assets retain their original compression for the main measurements.
4. The [CPU tests](../tests/probe_update_reference.cpp) use known light responses, shadows and moments. The [GPU tests](../tests/probe_update_rendering.cpp) include masked blockers, non-casters, textured and posed objects, a 14-update light decay, discontinuities and all three styles. [Rejected frames](../tests/frame_recovery.mm) cannot advance the volume. The [tool test](../tests/probe_update_tool.py) checks captures and rejects incomplete timings. A 41³ point-room grid exercised the split dispatch with 4,410,944 rays per update, zero hit/sky disagreements and a peak scaled filter difference below 4.4e-6. The six validation runs produced identical replay and worst-ray records to the measured runs.
5. Hiding all 13 advertised ray-related extensions with Vulkan Profiles preserved ordinary rendering, fixed probes, clustering, frame slots and recovery. The live benchmark exited with 77 and created no output. This simulates the capability check on the RTX card. Physical non-RT GPUs, Linux and macOS were untested.

### Opacity and visibility controls

Use the original compressed assets for the main comparison. To isolate opacity decisions, repeat `--live-probes` with `--ray-decode-alpha`. This expands the BC3 base maps used for masked or blended materials before upload and reports how many maps changed in `run.txt`. With 192×108, grid 1, four camera samples, nine timed updates and the same seed and probe resolutions as above, the CPU reference images remained identical with and without the control.

- **Bistro.** Expanding 11 maps reduced the maximum reflected error from 0.2794 to 0.1463 on the first rotation and from 0.4503 to 0.03549 on the second. At probe 6,105 lane 49, the CPU and GPU then selected the same triangle. At probe 6,621 lane 14 the primary triangle already matched. The difference was in the shadow ray. With sun visibility disabled in a separate diagnostic, the two red values were 0.44986 and 0.45032. With visibility enabled and decoded alpha, both were zero.
- **Sponza.** Expanding one map restored the matching primary triangle on the second rotation at probe 3,029 lane 0. Peak reflected error decreased from 0.1070 to 0.01424 on this rotation. The first rotation retained the same peak of 0.06716.

### Grazing angles

In the initial implementation, a tiny change in the sign of the shading normal's dot product with the outgoing ray could switch the entire response to the geometric normal. In Sponza at probe 7,617 lane 7 the CPU measured +2.80e-5, while the GPU measured −1.87e-5. Both paths reached the same triangle. Disabling sunlight visibility or expanding the opacity map left the discrepancy intact.

The [live shader](../engine/renderer/shaders/probe_light.comp) and [CPU replay](../engine/renderer/path/integrator.cpp) now blend the two direct responses over a cosine range from 0 to 0.025. This bounds the result without introducing a highlight along an intermediate normal. At the first rotation this reduced Sponza's peak per-channel reflected-light error from 0.1288 to 0.0672 and Bistro's reflected-light RMSE from 0.000955 to 0.000785. In four short control runs the difference in full-frame MAE stayed below 1e-6. The purpose is stability near the cutoff. The independent camera reference stayed byte-identical.

## Probe feedback measurements

[DDGI step 4](../engine/renderer/README.md#last-frame-probe-feedback) carries diffuse illumination from the previous volume into the next set of ray hits. [The benchmark](../tools/probe_update_compare.h) runs the same scene twice. **Feedback off** is the [step 3](#live-probe-measurements) control. It traces rays, lights the first hit and blends 97% history. **Feedback on** also reflects previous irradiance at that hit. **GI off** is the original raster baseline. The ordinary renderer and CPU-filled volumes remain available without ray queries.

### Reproduce the feedback comparison

Run the two built-in scenes from PowerShell at the repository root. The benchmark uses a fresh output directory and requires Vulkan ray queries. Omit `--no-validation` for correctness checks.

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake --build build\win --parallel --target path_trace'
$study = "build/benchmarks/probe-feedback/check-$(Get-Date -Format yyyyMMdd-HHmmss)"
$runs = @()
foreach ($scene in @("room", "bounce")) {
    .\build\win\path_trace.exe $scene --probe-feedback --view 1 --size 416x416 --samples 512 --bounces 8 --batch 32 --seed 156 --exposure 1 --threads 12 --grid 2 --probe-resolution 20 --probe-frames 240 --no-validation --output "$study/$scene"
    if ($LASTEXITCODE -ne 0) { throw "Feedback study exited with $LASTEXITCODE" }
    $runs += "$study/$scene"
}
python -B tools/probe_review.py @runs --hdr --output "$study/review.html"
if ($LASTEXITCODE -ne 0) { throw "Review generation failed" }
Start-Process "$study/review.html"
```

- For all six scenes, use the [same cases and settings as step 3](#reproduce-the-live-study) with `--probe-feedback` in place of `--live-probes` and a new study directory. The live API defaults to feedback and [probe classification](#probe-state-measurements). The earlier benchmark flags retain regular placement so the first-hit and feedback controls remain reproducible.
- Open **Ceiling panel** and drag the divider. **Emitters** shows the same direct panel contribution on either side. **Bounce** starts black in the control. **Added light** subtracts the control bounce from the feedback bounce in linear HDR before display exposure. This view requires `--hdr`. Try it in **Point light** to separate the extra reflections from the first one. Switch to **Feedback on / Path traced** to check what remains missing.
- The [viewer](../tools/probe_review.py) plots mean bounce luminance and RGB mean absolute error (MAE) at recorded updates. Use the pointer or arrow keys to inspect a checkpoint. The images above show the selected capture pair. Toon and zine previews use the same frozen volumes. The error table always measures the realistic shader.
- Each run starts with a fresh history and the same seed, grid, rotations and camera. There are two diagnostics, 24 warm-ups, 240 timed updates and a final capture at update 267 per mode. Two separate untimed sequences reproduce the bounce trajectory. The first and last images must match the corresponding snapshots. The checkpoint images never enter the GPU timing sample.
- `live-timing.csv`, `live-replay.csv`, `live-worst.csv` and `live-memory.csv` contain feedback data. The matching files in `control/` describe the first-hit run. `probe-comparison.csv` uses the same path-traced camera reference and opaque mask for all four variants. `feedback-convergence.csv` uses that mask for every checkpoint.

### Image accuracy and cost

Windows Release, RTX 4070 SUPER, driver 596.49, two frame slots. Same 512-sample rooms and 256-sample imported views as [step 3](#reproduce-the-live-study). Each cell gives mean absolute error per linear RGB channel, **feedback off → on**, relative to the path tracer. Smaller values are better.

| Scene | Bounce | Total diffuse | Full image |
| --- | ---: | ---: | ---: |
| Point room | 0.062286 → 0.014345 | 0.062286 → 0.014345 | 0.087053 → 0.038912 |
| Panel room | 0.062655 → 0.012781 | 0.068635 → 0.024449 | 0.090100 → 0.042747 |
| Flight Helmet | 0.001266 → 0.001145 | 0.002394 → 0.002387 | 0.017013 → 0.017071 |
| Sponza | 0.000889 → 0.000559 | 0.001063 → 0.001005 | 0.011571 → 0.012214 |
| Bistro | 0.003247 → 0.002751 | 0.005070 → 0.007044 | 0.010623 → 0.013776 |
| Bistro interior | 0.004315 → 0.004202 | 0.004317 → 0.004223 | 0.012262 → 0.012496 |

Bounce error fell on all six scenes. Total diffuse error fell on five. The full image improved by 55.3% in the point room and 52.6% in the panel room. It got worse by 0.34% on Flight Helmet, 5.55% in Sponza, 29.69% in Bistro and 1.91% in Bistro interior. The unchanged direct, sky, emission and reflection terms can already be too bright where feedback adds light.

- In Sponza, 92.9% of the added RGB energy in the full image landed in channels that had already reached or exceeded their reference value. Mean reflected specular luminance was 0.01178 against 0.00103 traced. Subtracting each image's specular residual for analysis changed the full error comparison to 0.002111 → 0.002014. The [current comparison](#reflections-and-feedback) measures sky visibility and the remaining shortfall in reflected scene light.
- In Bistro, the camera's sky contribution was 0.01044 against 0.00556 traced. Mean bounce rose from 0.00722 to 0.01111 against 0.00943 traced. More than 82% of the additional energy went to channels already at or above the reference value. The 31×11×32 grid spaces probes 6.096 world units apart.
- Grid check. Repeat Bistro with `--probe-resolution 64` instead of 32. The denser 61×19×64 grid reduced spacing to 2.963 world units. With feedback, diffuse MAE dropped from 0.007044 to 0.005659, still above 0.004767 without feedback on that grid. Mean bounce moved closer to the traced value at 0.00994. Memory for probe buffers rose from 182.5 to 1,240.5 MiB and median update time rose from 1.548 to 6.985 ms. Greater density helps in this scene but leaves substantial excess sky light.

The table below reports GPU milliseconds from the same update sequences. Total includes tracing, hit lighting and blending. Percentiles use per-submission totals. The maximum is the slowest feedback update. The control runs first, and clocks and scheduling varied. These timings describe this device and run. They exclude readback, CPU reference generation and the extra convergence replays.

| Scene | Light hits median off → on | Total median off → on | Total p95 off → on | Max on |
| --- | ---: | ---: | ---: | ---: |
| Point room | 0.151 → 1.674 | 0.966 → 1.976 | 1.782 → 7.409 | 11.290 |
| Panel room | 0.063 → 1.473 | 0.307 → 1.710 | 1.467 → 5.917 | 9.583 |
| Flight Helmet | 0.599 → 3.250 | 1.361 → 4.110 | 2.252 → 4.837 | 5.393 |
| Sponza | 0.935 → 1.452 | 1.478 → 1.839 | 2.060 → 2.432 | 2.958 |
| Bistro | 0.574 → 1.066 | 1.107 → 1.548 | 1.855 → 1.915 | 2.591 |
| Bistro interior | 0.220 → 1.671 | 0.718 → 2.292 | 1.537 → 2.817 | 3.044 |

The feedback lookup requires no new acceleration structure, ray dispatch, probe volume or per-frame CPU copy. Both modes use the [same buffer sizes](#gpu-update-costs). Sampling up to eight neighbors at every diffuse hit adds substantial GPU work. In particular, the first point-room run had an 11.29 ms spike. The timings are for static camera views with a fixed grid.

### Convergence, energy and synchronization

The point and ceiling-panel rooms isolate two ways of getting light into a volume. The point light already contributes through a lit wall on update 1. The emissive panel can first light another surface through feedback on update 2. The table gives mean **Bounce** luminance over 150,544 common opaque pixels for each view. Each reference uses 512 samples per pixel and an eight-bounce limit.

| Update | Point off | Point on | Panel off | Panel on |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 0.08566 | 0.08566 | 0.00000 | 0.00000 |
| 2 | 0.08559 | 0.08660 | 0.00000 | 0.00096 |
| 16 | 0.08569 | 0.09924 | 0.00000 | 0.01291 |
| 64 | 0.08579 | 0.12469 | 0.00000 | 0.03689 |
| 128 | 0.08564 | 0.13746 | 0.00000 | 0.04900 |
| 267 | 0.08617 | 0.14401 | 0.00000 | 0.05433 |
| 384 | 0.08602 | 0.14448 | 0.00000 | 0.05468 |
| 512 | 0.08569 | 0.14416 | 0.00000 | 0.05480 |
| 768 | 0.08610 | 0.14455 | 0.00000 | 0.05481 |
| 1024 | 0.08631 | 0.14495 | 0.00000 | 0.05494 |
| Traced | 0.15394 | 0.15394 | 0.06754 | 0.06754 |

To repeat the extended measurements, use `--probe-frames 997` for each room. The two runs reproduced every shared checkpoint through update 256 and both path-traced reference images byte for byte. At update 1,024, mean bounce was 94.2% of the reference in the point room and 81.4% in the panel room. Further accumulation alone did not recover all missing light. Feedback update times in ms (median / p95 / max) were 2.127 / 5.941 / 13.301 for the point room and 2.044 / 5.996 / 8.495 for the panel room.

- The [closed-box test](../tests/probe_update_rendering.cpp) uses six inward-facing emissive walls, eight probes and fixed rays. Each channel has a known diffuse reflectance `r` (0.96 after limiting an overbright red tint, 0.48 green, 0 blue). With source `E`, the first total is `E`. Every later update gives `T' = 0.97 T + 0.03 (E + r T)`. Emission stops after update 256. Over 385 updates, the largest observed difference at the checkpoints was 1.67e−6 with either one or two frames in flight. Resetting the dark box gave zero. The high-reflectance channel still held 1.256 after 129 dark updates, illustrating the lag of a fixed history weight.
- A second 16-update sequence rotates the rays and builds an independent CPU history from the same directions. Visibility rejected 4 of the 7,680 reflected lookups near edges. The largest CPU/GPU ray radiance difference was 4.77e−7. The [compiled graph](../engine/renderer/vulkan/frame_graph.cpp) is checked for the first read after the previous write. [Rejected submissions](../tests/frame_recovery.mm) preserve both the volume and the feedback setting.
- In the six paired runs, the first GPU volumes matched exactly. The final sky, emission and both distance moments matched for every texel. Direct and specular images also matched. With feedback enabled, CPU replay agreed on all 6,605,312 hit/sky decisions from the first two rotations. All 63,163,296 scalar filter checks passed with a maximum scaled error of 1.9521e−5. Across both rotations Bistro had the highest reflected ray MAE (0.000196) and a 0.4504 peak difference. See the [opacity controls](#opacity-and-visibility-controls) for the related first-hit differences.
- The six synchronization-validation runs matched the measured replay, worst-ray and memory records in each mode. The step 3 baseline, reference, cold and accumulated captures matched the new control in all 192 files checked. An independent read of the PFM files and masks reproduced all 168 error rows. A separate 41³ test traced 4,410,944 rays per update through the split dispatch. Hiding ray extensions preserved ordinary rendering and fixed probes. The feedback tool reported unsupported with exit 77 and created no output. Hardware checks used the RTX card. Physical non-RT hardware, macOS and Linux remain untested.

## Probe state measurements

[DDGI step 5](../engine/renderer/README.md#probe-states) checks each nominal center against geometry before tracing. **Regular grid** reproduces step 4 with feedback. **Classified** moves trapped probes out of solids, nudges surface contacts into free space and disables cells with no safe placement. Both runs use the same seed, ray rotations, camera and history weight. Each active cell traces 64 lighting rays. The original runs reported below traced all cells, including inactive ones. Classification adds a fixed 14-ray survey at each center. A proposed move gets a reverse sweep and a second survey.

### Reproduce the placement comparison

Run from the repository root in PowerShell with a Vulkan ray-query device. The two built-in rooms use no downloads. For the imported scenes use [the live study settings](#reproduce-the-live-study) with `--probe-states` and fresh output paths. Omit `--no-validation` for validation runs.

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake --build build\win --parallel --target path_trace'
if ($LASTEXITCODE) { throw "Build failed" }
$study = "build/benchmarks/probe-states/check-$(Get-Date -Format yyyyMMdd-HHmmss)"
$runs = @()
foreach ($scene in @("room", "bounce")) {
    .\build\win\path_trace.exe $scene --probe-states --view 1 --size 416x416 --samples 512 --bounces 8 --batch 32 --seed 156 --exposure 1 --threads 12 --grid 2 --probe-resolution 20 --probe-frames 240 --no-validation --output "$study/$scene"
    if ($LASTEXITCODE) { throw "Placement comparison exited with $LASTEXITCODE" }
    $runs += "$study/$scene"
}
python -B tools/probe_review.py @runs --hdr --output "$study/review.html"
if ($LASTEXITCODE) { throw "Review generation failed" }
Start-Process "$study/review.html"
```

- In **Ceiling panel**, choose **Probe map** or select one of the counts to locate a cell. Change the slice plane or layer. Select a cell to see its nominal center, actual position and offset in units of grid spacing. Green dots mark unchanged centers, gold diamonds show relocated probes, and red crosses mark inactive cells. Blue markers identify differences from the CPU survey. In the denser Bistro capture, enter probe `40793` to inspect a rejected exit through overlapping solids.
- Return to **Realistic** and choose **Light change**. It displays the absolute RGB difference in total diffuse light before exposure. It needs `--hdr`. **Diffuse error** compares each side with the path tracer. Try **Classified / Path traced** to check how close the result is. The **First classified** image shows the initial unblended update.
- `probe-placements.csv` records indexed XYZ coordinates, states and cell-relative offsets for the GPU and an independent CPU survey. `live-timing.csv` adds classification time and all three counters for every submission. `live-memory.csv` adds per-slot placement storage. The files in `control/` describe the regular grid. Both columns of `feedback-convergence.csv` now use feedback in this mode, with the control on the regular grid.
- For each side, collect two diagnostic rotations, 24 warm-up frames, 240 timed updates and a final capture at update 267. Additional replays check bounce convergence without introducing synchronous readbacks into the timing interval. The tool compares every placement at updates 1, 2 and 267. Counter totals are checked on every submission.

### Placement and image accuracy

Windows Release, RTX 4070 SUPER, driver 596.49, two frame slots. The rooms use 512 samples per pixel and the imported views use 256. Each error is the mean absolute difference per scene-linear RGB channel on the common opaque mask against the CPU path tracer. Each pair shows **regular grid → classified**. The percentage change uses unrounded diffuse errors. Lower error is better. The final row repeats the Bistro exterior with `--probe-resolution 64`.

| Scene | Valid | Relocated | Inactive | Diffuse MAE | Diffuse change | Full-image MAE |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Point room | 7,381 | 194 | 425 | 0.014345 → 0.014097 | −1.73% | 0.038912 → 0.038747 |
| Panel room | 7,381 | 194 | 425 | 0.024449 → 0.024315 | −0.55% | 0.042747 → 0.042795 |
| Flight Helmet | 8,856 | 293 | 1,219 | 0.002387 → 0.002323 | −2.65% | 0.017071 → 0.017078 |
| Sponza | 6,200 | 565 | 2,279 | 0.001005 → 0.001001 | −0.40% | 0.012214 → 0.012291 |
| Bistro | 10,462 | 191 | 259 | 0.007044 → 0.007155 | +1.57% | 0.013776 → 0.013923 |
| Bistro interior | 5,221 | 28 | 31 | 0.004223 → 0.004194 | −0.69% | 0.012496 → 0.012456 |
| Bistro, 64 | 70,134 | 1,338 | 2,704 | 0.005659 → 0.005702 | +0.75% | 0.011987 → 0.012316 |

Of 51,604 centers on the six standard grids, 45,501 stayed in place, 1,465 moved and 4,638 were disabled. Diffuse error decreased in five views. Full-image error decreased in the point room and Bistro interior. In the panel room the diffuse error fell 0.55% while full-image error rose 0.11%. Direct and specular captures stayed byte-identical across placement modes. Residuals from those terms can cancel or compound diffuse errors.

- **Bistro exterior.** At 6.096 units between centers, the mean sky luminance was 0.01044 → 0.01053 against 0.00556 traced. The 14 survey rays estimate whether a probe is inside a solid. They cannot resolve all the gaps, thin surfaces and occlusion between widely spaced probes.
- **Contact distance.** An earlier test applied the same clearance rule inside and outside solids. It tried to keep free probes 12% of a grid spacing away from nearby surfaces. Diffuse MAE rose to 0.007673 in Bistro and 0.004543 in the interior. Applying only that exterior adjustment to Bistro gave 0.007575. The current rule leaves those probes in place except within 0.1% of a spacing, where it targets 0.5%. Exits from solids still target 12%.
- **Grid density.** Changing the exterior from 31×11×32 to 61×19×64 reduces spacing to 2.963. This lowered classified diffuse MAE by 20.31% and required 6.80 times as much probe storage. Mean sky luminance was 0.00962 → 0.00970 for this pair. Relative to regular placement at this density, classification raised diffuse error by 0.75%.

### GPU cost of probe states

GPU milliseconds over the 240 timed updates per side. Each total is the sum of classification when enabled, tracing, hit lighting and blending on the same submission. The maximum and memory columns refer to the classified run. The timed updates had no hierarchy rebuilds, uploads or synchronous captures. With pass profiling enabled, the renderer copies three delayed counts (12 bytes) for each classified submission. That copy sits outside the total.

| Scene | Classify median | Classify p95 | Total median | Total p95 | Max | MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Point room | 0.025 | 0.040 | 3.438 → 2.591 | 4.129 → 4.855 | 8.217 | 134.3 |
| Panel room | 0.043 | 0.052 | 2.936 → 4.093 | 3.846 → 6.166 | 8.121 | 134.3 |
| Flight Helmet | 0.141 | 0.150 | 1.929 → 3.527 | 3.943 → 4.405 | 5.041 | 174.0 |
| Sponza | 0.082 | 0.092 | 2.138 → 1.335 | 2.606 → 1.957 | 2.238 | 151.8 |
| Bistro | 0.094 | 0.119 | 1.745 → 1.661 | 2.324 → 2.412 | 2.705 | 183.2 |
| Bistro interior | 0.085 | 0.089 | 1.054 → 2.268 | 1.693 → 2.764 | 2.970 | 88.6 |
| Bistro, 64 | 0.364 | 0.371 | 7.844 → 7.704 | 8.195 → 7.997 | 8.146 | 1,245.0 |

The regular grid ran first in each paired capture. Timing varied across the entire frame. In Flight Helmet the extra pass took 0.141 ms at the median, but the difference between median totals was 1.598 ms. To repeat the longer timing check, use `--probe-frames 997 --samples 16 --batch 16` for the point room, Flight Helmet and Bistro interior. That gives 1,024 updates per side. Only this timing check uses the lower camera sample count. At all 11 shared checkpoints through update 256, regular and classified bounce luminance each reproduced the original value. The longer sequences gave the following update times in ms and mean scene-linear bounce luminance, regular → classified.

| Scene | Update median | Update p95 | Update max | Bounce luminance at 1,024 |
| --- | ---: | ---: | ---: | ---: |
| Point room | 3.770 → 3.635 | 4.664 → 5.475 | 9.442 → 8.281 | 0.144955 → 0.144890 |
| Flight Helmet | 3.167 → 3.917 | 5.541 → 5.047 | 6.634 → 5.933 | 0.000784 → 0.000823 |
| Bistro interior | 2.190 → 2.339 | 2.677 → 2.881 | 3.277 → 3.653 | 0.008666 → 0.008592 |

A separate local timing check alternated blocks in both orders. The first four blocks ran classified, regular, regular, classified. The last four ran regular, classified, classified, regular. Each block started with empty history, reused the same rotations and discarded the first 26 frames. The next 120 frames per block gave 480 samples per mode and scene. No captures occurred in the blocks. The table gives median and p95 GPU times in ms for this check, regular → classified.

| Scene | Update median | Update p95 | Frame median | Frame p95 |
| --- | ---: | ---: | ---: | ---: |
| Point room | 3.862 → 3.214 | 4.552 → 4.087 | 4.212 → 3.559 | 4.922 → 4.441 |
| Flight Helmet | 4.107 → 3.250 | 4.820 → 4.056 | 4.480 → 3.679 | 5.221 → 4.526 |
| Bistro interior | 2.203 → 2.407 | 2.736 → 2.941 | 4.280 → 4.568 | 5.049 → 5.202 |

In Flight Helmet the median difference reversed when we varied the run order. Moving the origins can affect traversal. Inactive cells skip hit lighting. Both effects enter the total. The classification pass is timed separately above. These device measurements depend on scene, scheduling and run order.

The step 5 build used 2,896 bytes per probe in each of the two volumes. Including intersection, direction and radiance buffers for both frame slots brings the regular grid to 17,568 bytes per cell. Enabling classification adds a 16-byte header and 16 bytes per cell to each slot. The classified total is 17,600 bytes per cell plus 32 bytes. The step 4 binary used 17,536 bytes per cell. These estimates exclude geometry, materials, acceleration structures, staging, diagnostic readbacks, capacity rounding and allocator overhead.

### Probe state checks

- The [CPU tests](../tests/probe_update_reference.cpp) and [Vulkan tests](../tests/probe_update_rendering.cpp) place probes inside a solid and a thin mirrored slab, near a free surface and in open space. An additional blocker lies less than one offset increment beyond the exit. Sweeping the segment rejects the move even though the proposed endpoint is clear. Masked holes and blended surfaces also have independent checks.
- The [overlapping solids test](../tests/probe_ray_scene.h) puts a second box around the thin slab. At the proposed position, the slab hides five directions and a small blocker hides one. The other eight directions hit back faces of the enclosing box. The old test accepted that position on both CPU and GPU. Requiring at least seven directions clear of back faces now rejects it. Removing the enclosing box restores the move.
- A red source faces one side of a slab one tenth of a grid spacing thick and a blue source faces the other. At 81 positions per side the offline fill had a minimum same-side signal of 0.762 and zero measured cross-channel light. The first two live updates, with one or two frame slots, had a minimum same-side signal of 0.753 and a peak opposite-side value of 0.000089. These are scene-linear values for this fixture. The [raster test](../tests/probe_rendering.cpp) also compares all 18,816 pixels with CPU lookup, including bright stale data in inactive cells.
- The moving geometry check changes a relocated offset, restores the regular center, covers it completely and uncovers it. A changed cell must reproduce a fresh light and distance convolution. Its neighbor retains 97% of its own history. The hit shader also rejects previous samples from changed neighbors. Another test rotates a skinned triangle over a fixed center. [Failed queue submissions](../tests/frame_recovery.mm) leave the published grid and mode intact.
- The 41³ stress case spans more than 65,535 workgroups. All 68,921 placements agreed with CPU classification, including 681 relocated and 5,319 inactive cells. Each update traced 4,410,944 lighting rays. With 13 ray-related extensions hidden via Vulkan Profiles, fixed volumes and ordinary rendering passed on this GPU. The live tool returned 77 without creating a capture directory. Physical non-RT hardware, Linux and macOS remain untested.
- On the six standard grids, GPU placement matched every independently computed CPU state and offset. CPU replay using the captured positions and directions agreed on all 6,605,312 hit or sky decisions over the first two rotations. The 63,163,296 scalar light and moment checks passed with maximum scaled error 1.9521e−5. Individual ray colors can still disagree. In Bistro the reflected ray MAE was 0.000205, with a peak difference of 0.4504. See the [material and opacity checks](#opacity-and-visibility-controls).
- On the dense grid, the two paths agreed on all 74,176 cell placements. Before the overlapping solids fix, a tie between two opaque surfaces with opposite normals 2.09653 spacings from the proposed position of probe 40,793 left the CPU with eight back-face hits and the GPU with nine. The revised check rejects this placement on both paths. The stricter check disabled 48 additional GPU positions on this grid and six on the standard grids.
- One of 9,494,528 lighting rays differed on hit versus sky in dense Bistro. At rotation 0, probe 44,759, lane 21, the GPU hit masked triangle 4,598 of draw 77. CPU replay saw sky. The regular grid had the same disagreement. Repeating the validation capture with `--ray-decode-alpha` decoded 11 BC3 maps and resolved that sample. Both modes then disagreed at probe 42,507, lane 60 instead. The placement files, comparison masks and path-traced references were byte-identical with both texture settings. The main measurements use the original compressed assets.
- All 175 step 4 files checked against the new regular grid and reference matched byte for byte. All seven synchronization validation runs matched the final placements, replays, worst-ray records and memory tables. Independent reads of the HDR images and masks reproduced all 196 error rows across the seven comparisons.

## Probe motion measurements

The [motion study](../tools/probe_motion.h) covers [adaptive probe history](../engine/renderer/README.md#fast-changes) and [nested scrolling grids](../engine/renderer/README.md#nested-grids). The offline [review](../tools/probe_motion_review.py) pairs recorded PNGs with measurements from linear HDR images. Use **Fast changes** for moving lights, edits and streaming. Select **Scrolling grids** for camera motion and grid coverage. Switch the third image to **CPU path tracer** for an independent target. Use the arrow keys to step through saved images or select an update on the graph. In dark scenes try +2 or +4 stops. Each preview is mapped from the original floating-point pixels at that exposure. The grid colors and numeric errors stay unchanged.

### Reproduce the motion study

Run in PowerShell from the repository root on a machine with Vulkan ray queries. The two rooms are built in. The review requires the asset I/O build for PNG output. [Prepare the imported assets](#get-or-rebuild-the-assets) for the other four entries. Use fresh output paths and keep the HTML with its run directories. For an initial check, keep just the first entry and lower `--samples` and `--probe-frames`. Use the full frame count to compare settling. Omit `--no-validation` for validation runs. An unsupported live study returns 77 before creating a directory.

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake --build build\win --parallel --target path_trace'
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
$study = "build/benchmarks/probe-motion/check-$(Get-Date -Format yyyyMMdd-HHmmss)"
$cases = @(
    "bounce 20 416x416 2 512 8"
    "room 20 416x416 2 512 8"
    "helmet 32 384x288 2 256 6"
    "sponza 28 384x216 4 256 6"
    "bistro 32 384x216 4 256 6"
    "interior 24 384x216 4 256 6"
)
$runs = @()
foreach ($case in $cases) {
    $scene, $resolution, $size, $grid, $spp, $depth = $case.Split(" ")
    .\build\win\path_trace.exe $scene --probe-motion --view 1 --size $size --samples $spp --bounces $depth --seed 156 --exposure 1 --threads 12 --grid $grid --probe-resolution $resolution --probe-frames 192 --no-validation --output "$study/$scene"
    if ($LASTEXITCODE -ne 0) { throw "Motion study exited with $LASTEXITCODE" }
    $runs += "$study/$scene"
}
python -B tools/probe_motion_review.py @runs --verify --output "$study/review.html"
if ($LASTEXITCODE -ne 0) { throw "Review generation failed" }
Start-Process "$study/review.html"
```

`--probe-motion` takes 8 to 4,096 updates per mode and a grid resolution from 4 to 64, subject to device limits. It uses 64 lighting rays per active cell and per update, in addition to placement and visibility queries. It runs separately from `--probe-rays`, `--live-probes`, `--probe-feedback`, `--probe-states` and `--probes`. These Windows Release measurements used an AMD Ryzen 7 3700X and a GeForce RTX 4070 SUPER with NVIDIA driver 596.49. All comparisons use view 1, seed 156, two frame slots and clustered shading. Both spatial and temporal camera AA are disabled. The renderer downsamples an enlarged drawable at the same subpixel positions as the CPU camera rays. The timed runs have Vulkan validation disabled.

### Lighting response

The lighting test in the point room isolates **diffuse bounce**. The initial previews use twice the recorded exposure. The metallic sphere has almost no diffuse reflectance, so it looks black in this layer. The metrics use unscaled scene-linear RGB. Both histories start in the same scene, with 240 warmup updates and matching ray rotations. The first case moves the lamp over 16 updates. The other cases make a single edit on the first update. One repaints the back wall with blue emission, another uploads a new opaque blocker, and the last extinguishes the room's only light.

The steady target starts independently in the final scene and gets the same warmup and per-frame rotations. This separates settling from residual spatial error. A separate CPU camera trace measures transport error against the final state. Neither target participates in the filter.

- **Settling** counts the first update in the final scene as one. Error must reach at most 10% of the fixed filter's error on that update, stay there for the rest of the run and have at least four qualifying observations.
- **Early variation** sums absolute differences over the first 16 intervals after the change, subtracts the absolute net change in each pixel channel and divides by 16. Averaging these values measures reversals and overshoot while discounting monotone convergence.
- **Late flicker** averages the last 32 frame-to-frame RGB differences. The control keeps 97% history. The adaptive filter can shorten or reset it for affected cells and then recovers the same steady weight.

The point room uses 8,000 probes. Values show the fixed filter → adaptive filter. The last column measures mean absolute RGB error against the CPU path tracer on the eighth update in the new state.

| Edit | Updates to settle | Early variation | Late flicker | CPU error at 8 |
| --- | ---: | ---: | ---: | ---: |
| Lamp moves | 124 → 17 | 0.000078 → 0.001271 | 0.000350 → 0.000335 | 0.06321 → 0.01630 |
| Wall and glow | 157 → 45 | 0.000342 → 0.002441 | 0.000525 → 0.000526 | 0.02801 → 0.01843 |
| New blocker | 120 → 16 | 0.000137 → 0.001559 | 0.000511 → 0.000500 | 0.11054 → 0.02617 |
| Light off | 132 → 1 | 0.000000 → 0.000000 | 0.000092 → 0.000000 | 0.10115 → 0.00000 |

The adaptive filter reached the target sooner in all four edits. The first three show more short-term variation, most visibly on the repainted wall and the ceiling. Late flicker is close to the fixed filter. Switching off the only source in the closed room clears indirect light in one update. The other cases retain spatial error even after temporal settling. For example, at the end of the blocker run the adaptive error against the CPU was 0.02114, versus 0.02064 for the fixed control.

### Scrolling and zoom

Both modes follow the same path. The uniform grid fits the scene. Both runs warm up for 160 updates before the first image at this frame count. The scrolling grid uses four cubic levels. The number of centers per side is `max(4, round(cbrt(uniform_count / 4.5)))`. The initial finest level spans about 30% of the longest scene axis. The original camera-centered runs used the midpoint on each out-of-bounds axis. Pass `--probe-focus camera` for this control. The current default is `--probe-focus surface`.

At update 64 the focal length increases by 55% and a fifth, finer level halves the minimum spacing. The other four spacings stay in place. The blend follows the unsnapped focus and eases interpolation off a departing column at each scroll. The camera cuts at update 128. The study calls `reset_history` for screen history while the overlapping world cells remain available. It zooms out at 160. The study counts overlapping world cells before testing placements or scene changes. These original runs traced 64 rays per cell. Current runs [skip inactive cells](#probe-storage-and-tracing). CPU references at updates 0, 96 and 128 measure full-image RGB error, including direct and specular differences.

The level map shows each pixel's blend. From fine to coarse the colors are mint, blue, amber, pink and purple. A zoom inserts a new mint level. The same spacing then has a different color because its index has changed. Use the spacing values in the legend to follow a level across zoom.

Each error column compares the uniform grid → nested grids. The middle view has 32 updates to settle after zooming. The cut is measured on its first frame.

| Scene | CPU error at 0 | CPU error at 96 | CPU error at 128 | Cells retained on zoom | Cells retained at cut |
| --- | ---: | ---: | ---: | ---: | ---: |
| Point room | 0.03595 → 0.03574 | 0.04847 → 0.04795 | 0.04870 → 0.04785 | 6,912 / 8,640 | 7,344 / 8,640 |
| Ceiling panel | 0.03924 → 0.04002 | 0.04550 → 0.04582 | 0.04514 → 0.04622 | 6,912 / 8,640 | 7,344 / 8,640 |
| Helmet | 0.00221 → 0.00230 | 0.00445 → 0.00468 | 0.00444 → 0.00468 | 8,788 / 10,985 | 10,309 / 10,985 |
| Sponza | 0.01230 → 0.01263 | 0.01206 → 0.01262 | 0.01203 → 0.01276 | 8,788 / 10,985 | 9,347 / 10,985 |
| Bistro exterior | 0.01375 → 0.01635 | 0.01605 → 0.02066 | 0.01140 → 0.01130 | 8,788 / 10,985 | 9,217 / 10,985 |
| Bistro interior | 0.01339 → 0.01654 | 0.00858 → 0.00869 | 0.00809 → 0.00954 | 5,324 / 6,655 | 5,929 / 6,655 |

All four original levels survive the zoom in each scene. The camera cut preserves between 83.9% and 93.8% of the cells. Preserving history does not guarantee a more accurate image. The nested grid lowers error in 4 of these 18 views. They are the three point-room views and the Bistro exterior cut. The largest regression is the exterior zoom. The uniform and nested layouts have different cell counts, and the extra density near the camera can land in empty space.

Across 17 ordinary scrolls, the nested grid kept 145,067 of 150,440 cells (96.4%) in total. In each scene the largest full-image RGB change on a scroll was below the largest on a pan without scrolling. For example, Bistro exterior peaked at 0.00787 on a scroll and 0.01200 on an ordinary pan. This excludes the zoom, cut and return to the wide view. Moving-camera differences include changing visibility and can hide a small local flash. The stationary tests below isolate boundary behavior.

#### Focus placement

A separate control kept the same cameras, ray rotations, grid dimensions and capture times. The first pass reproduced all 18 nested images and their level maps byte for byte. For the second pass, a single CPU center ray at the initial camera supplied a depth for the whole route. The grid followed `eye + forward * depth`. This is a diagnostic for an inspection or orbit camera. The engine lets the caller choose the focus.

The table shows the original focus → projected focus at update 96. Coverage is a conservative estimate of the share of pixels where the finest level supplies more than half the blend. In these five-level captures the finest color has 0.68 green and the other colors have at most 0.33. Pixels above 0.506 in the linear green channel qualify even after downsampling. The diagnostic measures how levels blend, independently of how many probes pass the visibility test.

| Scene | Depth | Finest coverage | CPU error |
| --- | ---: | ---: | ---: |
| Point room | 4.181 | 0.00% → 0.17% | 0.047950 → 0.048067 |
| Ceiling panel | 4.181 | 0.00% → 0.17% | 0.045817 → 0.043782 |
| Helmet | 0.693 | 0.00% → 0.92% | 0.004682 → 0.004678 |
| Sponza | 17.601 | 0.00% → 2.02% | 0.012624 → 0.012078 |
| Bistro exterior | 19.447 | 3.96% → 62.25% | 0.020662 → 0.013947 |
| Bistro interior | 7.111 | 0.00% → 4.09% | 0.008687 → 0.007880 |

Projecting the focus reduced error relative to the original focus in 13 of the 18 camera views. Against the uniform grid, the projected focus gave lower error in 7 of 18. It helped both Bistro views substantially at zoom, but made every point-room view slightly worse. A single center ray can also land on a wall or miss the subject. Use a known subject position when available.

### Frame time and memory

A separate timing sequence collects delayed timestamps and placement counts by submission ID without image or ray readback. It warms up for 40 updates per mode. The nested pass reserves the fifth level's storage during warmup with `ProbeUpdate::reserve_probes`. Camera timing runs before camera diagnostics, so diagnostics cannot hide a first-use allocation. The [separate first zoom test](#first-zoom) compares reserving space to growing at the zoom itself. Each mode covers 192 submitted updates. The 95th percentile uses nearest rank.

- **Update** adds classification, ray traversal, hit lighting and blending. **Frame** also includes hierarchy builds, rendering, uploads and GPU waits. The largest frame and the largest update can occur at different times.
- **CPU prep** uses `frame.instances_ms`. It includes motion, instances, probe preparation and delayed query collection. `cpu_ms` in `timing.csv` measures the full polling and submission call, including blocking waits. Neither is a GPU duration.
- **Active bytes** in the original runs below included both 2,912-byte volumes and each slot's hits, directions, radiance and placements. The [shared streams](#probe-storage-and-tracing) now reduce the two-slot total from `17,632 × cells + 32` to `11,744 × cells + 32` bytes. Reserved space and storage retained after a zoom can exceed these counts. `allocated_bytes` tracks all renderer device allocations, including scene resources. `tracking_bytes` counts the CPU storage for one scene snapshot. These figures exclude the review images and offline CPU path tracer.

The two values for each duration give the median / p95 in milliseconds. Active probe memory is the peak in MiB. Frame peak is the largest observed GPU frame in milliseconds.

| Case | Mode | Update | Frame | Frame peak | CPU prep | Active MiB | Tracking KiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Lamp moves | Fixed | 2.402 / 4.031 | 2.662 / 4.420 | 4.711 | 0.057 / 0.073 | 134.5 | 0.0 |
| Lamp moves | Adaptive | 4.018 / 4.805 | 4.436 / 5.220 | 5.562 | 0.071 / 0.087 | 134.5 | 1.9 |
| Wall and glow | Fixed | 2.189 / 3.703 | 2.633 / 4.093 | 4.341 | 0.052 / 0.082 | 134.5 | 0.0 |
| Wall and glow | Adaptive | 3.890 / 4.543 | 4.337 / 5.011 | 5.179 | 0.053 / 0.074 | 134.5 | 1.9 |
| New blocker | Fixed | 2.339 / 3.801 | 2.599 / 4.189 | 26.319 | 0.057 / 0.078 | 134.5 | 0.0 |
| New blocker | Adaptive | 3.987 / 6.271 | 4.436 / 7.163 | 22.267 | 0.064 / 0.085 | 134.5 | 2.0 |
| Light off | Fixed | 2.147 / 3.627 | 2.382 / 3.978 | 10.036 | 0.066 / 0.109 | 134.5 | 0.0 |
| Light off | Adaptive | 3.562 / 4.308 | 3.992 / 4.727 | 5.320 | 0.067 / 0.086 | 134.5 | 1.9 |
| Point room | Uniform | 2.841 / 3.651 | 3.221 / 4.042 | 4.474 | 0.069 / 0.101 | 134.5 | 1.9 |
| Point room | Nested | 2.627 / 7.441 | 3.003 / 8.470 | 10.447 | 0.074 / 0.098 | 145.3 | 1.9 |
| Ceiling panel | Uniform | 2.698 / 4.043 | 3.028 / 4.381 | 4.498 | 0.071 / 0.085 | 134.5 | 2.0 |
| Ceiling panel | Nested | 3.501 / 4.847 | 4.023 / 5.433 | 5.958 | 0.077 / 0.092 | 145.3 | 2.0 |
| Helmet | Uniform | 1.672 / 2.899 | 1.892 / 3.273 | 3.510 | 0.061 / 0.092 | 174.3 | 1.2 |
| Helmet | Nested | 3.054 / 4.364 | 3.666 / 4.972 | 5.114 | 0.071 / 0.091 | 184.7 | 1.2 |
| Sponza | Uniform | 1.491 / 2.178 | 4.425 / 5.417 | 6.832 | 0.336 / 0.398 | 152.1 | 76.0 |
| Sponza | Nested | 1.649 / 2.661 | 4.739 / 5.729 | 5.889 | 0.344 / 0.409 | 184.7 | 76.0 |
| Bistro exterior | Uniform | 1.652 / 2.279 | 4.123 / 5.322 | 6.469 | 1.000 / 1.194 | 183.5 | 298.4 |
| Bistro exterior | Nested | 1.389 / 2.361 | 4.116 / 5.587 | 6.852 | 1.009 / 1.183 | 184.7 | 298.4 |
| Bistro interior | Uniform | 1.147 / 2.107 | 2.600 / 4.267 | 4.653 | 1.230 / 1.470 | 88.8 | 387.0 |
| Bistro interior | Nested | 1.735 / 3.543 | 4.416 / 5.819 | 6.151 | 1.251 / 1.506 | 111.9 | 387.0 |

#### Streamed geometry

The new blocker supplied 1,968 bytes on the first update. The adaptive GPU frame measured 22.267 ms, including 0.004 ms for transfer, 17.724 ms before the first pass, 0.158 ms of hierarchy builds and 3.948 ms of probe work. The fixed filter also peaked on that update at 26.319 ms. Its interval before the first pass was 23.145 ms.

The [profiler](../engine/renderer/vulkan/profiler.cpp) starts timing at the upload when one exists. It records the interval from transfer completion to the first graph marker separately. The [submission](../engine/renderer/vulkan/swapchain.cpp) lets transfers run ahead of the graphics batch, which waits for the display image. This interval can include queue and presentation waits. A single timestamp pair cannot attribute it to a specific wait or measure displayed frame cadence.

A separate control repeated each condition eight times at two positions in a 16-update run. The first variant inserts the change immediately after draining 40 warmup submissions. The second inserts it at update 9 with the queue running. All 64 trials use the same point room, camera and 8,000 adaptive probes. The table shows medians in milliseconds for the second variant. The first four columns measure the event. The last two average CPU time over the eight calls beginning with the event. Slot wait is part of call time.

| Change | Transfer | Before graph | Build | Probes | CPU call | Slot wait |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| No change | 0.000 | 0.002 | 0.000 | 4.824 | 13.301 | 13.035 |
| Draw resident mesh | 0.000 | 0.002 | 0.060 | 4.000 | 13.260 | 12.934 |
| Upload only | 0.002 | 17.669 | 0.000 | 4.393 | 13.311 | 13.015 |
| Upload and draw | 0.002 | 17.268 | 0.157 | 4.346 | 13.345 | 13.008 |

An upload alone reproduces the long interval even without drawing a new object. Adding the same blocker using resident geometry does not. Immediately after the warmup drain, the interval before the first pass was 17.271 ms for upload alone and 16.720 ms for upload and draw. The eight-call CPU means were 9.991 and 9.990 ms respectively, versus 9.992 ms with no change. These measurements do not show an additional 17 ms of wall time from uploading this mesh. Most of the CPU time in this workload was spent waiting for a frame slot.

#### First zoom

A separate local timing run isolated the first transition to five levels. It used the same renderer, scenes and resolutions with a horizontal sinusoidal pan about the subject center. Each run warmed up for 40 submissions, zoomed in at update 48 and zoomed out at 144 of 192. The first two updates after zooming in touch different frame slots.

The table shows CPU preparation in milliseconds for updates 48 / 49. The growth column is the net change in device memory from 47 to 49, including any older buffers still referenced by a frame. The last column gives the worst preparation time at those updates in the three subsequent reserved runs.

| Scene | Grow on demand | Reserve at startup | Growth in MiB | Later peak, ms |
| --- | ---: | ---: | ---: | ---: |
| Point room | 3.866 / 4.768 | 0.061 / 0.070 | 33.0 → 0.0 | 0.088 |
| Sponza | 4.417 / 5.364 | 0.284 / 0.343 | 57.8 → 0.0 | 0.411 |
| Bistro exterior | 5.383 / 6.850 | 0.817 / 1.144 | 31.5 → 0.0 | 1.150 |

Reserving moves the cost to warmup and holds the larger footprint even when zoomed out. The first zoom activates the new cells and still pays for their rays. With no hint, each slot grows when needed and reuses the allocation on subsequent zooms. These numbers measure the probe-related workload of this camera route. Mesh streaming or a change in render resolution can cause independent stalls.

#### Repeated timings

Single passes are sensitive to run order and GPU clock changes. A separate control repeated both modes in order A B B A B A A B. Each value is the median of four per-run medians in milliseconds. Static and moving rows show fixed → adaptive. Zoom rows show uniform → nested with the larger footprint reserved. These controls did not read back images or per-ray data.

| Scene | Case | CPU prep | Probe update | GPU frame |
| --- | --- | ---: | ---: | ---: |
| Point room | Static | 0.058 → 0.065 | 3.865 → 3.743 | 4.304 → 4.178 |
| Point room | Moving lamp | 0.065 → 0.061 | 3.601 → 2.750 | 4.039 → 3.072 |
| Point room | Zoom | 0.064 → 0.066 | 3.897 → 2.905 | 4.355 → 3.375 |
| Sponza | Static | 0.283 → 0.302 | 1.315 → 1.318 | 4.090 → 4.105 |
| Sponza | Zoom | 0.306 → 0.320 | 1.282 → 1.892 | 3.939 → 5.123 |
| Bistro exterior | Static | 0.922 → 0.981 | 1.468 → 1.501 | 3.764 → 3.757 |
| Bistro exterior | Zoom | 0.955 → 0.946 | 1.361 → 1.285 | 3.531 → 3.796 |

Scrolling did not consistently lower frame times. For example, the Sponza camera run costs 1.18 ms more per GPU frame at the median. The main benefit is controlling spatial coverage as the camera moves. Both the total cell count and the number of levels sampled affect the cost. The moving light uses the same ray count and the same passes with both filters. Interpret its timing difference as run-to-run variation until measured with locked GPU clocks.

### Motion checks

`changes.csv` records error, luminance and frame differences. `route.csv` records each camera pose, grid origin, cell counts and reference errors. `timing.csv` links timings to submitted updates. `motion.txt` records the command, frame slots and completion. The [review generator](../tools/probe_motion_review.py) checks submission and frame order, pairings, active memory, timing totals and world-space overlap. With `--verify` it also recomputes the captured errors from the PFMs.

- The [CPU tests](../tests/probe_volume_test.cpp) compare integer history remapping with brute-force matches, including negative coordinates, decimal spacing and large offsets. A bright column entering or leaving the blend must not flash on a stationary surface. The [pixel checks](../tests/probe_rendering.cpp) also verify this on the GPU. The large-world test holds 99 pixels steady across a scroll at X = 524,288 with 0.1 spacing.
- The [live tests](../tests/probe_update_rendering.cpp) exercise one and two frame slots, rapid edits, motion, simultaneous scrolling and a material change, rejected updates, exposure of fresh cells and a complete cut away from old coverage. Across 42 CPU/GPU comparisons of scrolling volumes, maximum texel differences were 1.79 × 10⁻⁷ for light and 7.46 × 10⁻⁶ for moments in cell or squared-cell units. The renderer also completed 41³ cells with 4,410,944 rays per pass.
- The six replays with synchronization validation produced the same 801 GPU HDR images and 2,147 GPU preview PNGs byte for byte. The change and route records matched after excluding the path tracer column. Timing records agreed on cell counts, state changes and upload bytes. These replays used only 16 CPU samples per pixel to reduce the run time. The 22 full-sample CPU reference images in the review were checked separately against an earlier full-sample run. All 22 matched byte for byte.
- All 89 Windows Release tests passed with Vulkan synchronization validation, including the [motion CLI test](../tests/probe_motion_tool.py). The graph build passed 49 headless tests, the asset build passed 28, and seven CPU tests passed with MSVC AddressSanitizer.
- Without the 13 advertised ray-related extensions, two explicit fallback checks and five desktop tests passed. The state and motion studies both returned exit code 77 and left no partial output. This uses Vulkan Profiles on the same card. Physical non-RT hardware, macOS and Linux are untested.

## GPU-driven geometry measurements

These commands use the production renderer. The first compares moving views against an unculled reference. The second reports pass costs and draw counts on a fixed view.

```powershell
.\build\win\render_bench.exe bistro --geometry gpu --aa temporal --compare-geometry
.\build\win\render_bench.exe bistro --geometry gpu --aa temporal --profile-graph --no-validation
```

- `--geometry auto|legacy|reference|gpu|hiz|predict` works in `render_bench`, `globe` and the battlefield replay viewer. [Selection and resource rules](../engine/renderer/README.md#gpu-driven-geometry) describe the device checks, LODs, shader bindings and fallback.
- `legacy` retains direct ordinary draws, the old instancing modes and CPU shadow tile rejection. `reference` turns off visibility and shadow rejection, retaining the same LOD selection. `gpu` builds the camera and shadow lists in compute. `hiz` retests camera candidates against current depth. `predict` also uses the preceding depth pyramid as a prepass hint.
- `--compare-geometry` captures scene-linear HDR before tone mapping. It selects `gpu` when the option is left at `auto`. The [comparison](../tools/bench_geometry.h) resets history and replays the same two-frame sequence on both paths for each of four camera positions. It fails on nonfinite values, a missing pass or absolute channel error above 0.001. With timing enabled it runs after the measured frames.
- `--no-indexed-textures` on `render_bench` forces per-material bindings while retaining GPU selection. Custom surfaces keep their own binding convention in both paths. `--no-shadow-culling` isolates the shadow test. Keep `--light-mode single` separate from modes requiring a depth pyramid.

### Fixed views

Windows Release working tree based on `ec521d8`, MSVC 19.44, RTX 4070 SUPER, NVIDIA 596.49. Both scenes use the first camera at 1280×720, native temporal AA, default lighting, cascaded shadows, two frame slots, graph timing, indexed textures where supported and no API validation. Run each mode three times, changing order between rounds.

```powershell
foreach ($scene in 'sponza','bistro') {
    foreach ($mode in 'reference','legacy','gpu','hiz','predict') {
        .\build\win\render_bench.exe $scene --geometry $mode --aa temporal --frames-in-flight 2 --profile-graph --no-validation
    }
}
```

Each cell reports the median of three runs' corresponding percentiles, with 30 warmup and 120 measured frames per run. The range covers the three GPU medians. CPU submission sums preparation, recording and the queue call **per frame** before taking percentiles. This includes collecting the preceding completed slot's counters. It excludes acquire, waiting to reuse a slot and presentation. Visibility and packing are separate GPU p50 markers. The later pair excludes the shared pyramid reduction. Graph timestamps can include queue waits and overlap.

| Scene | Mode | CPU p50 / p95 ms | GPU p50 / p95 ms | GPU p50 range ms | Visibility + packing ms | Depth retest + packing ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Sponza | `reference` | 0.535 / 0.655 | 4.979 / 5.337 | 4.882–5.117 | – | – |
| Sponza | `legacy` | 0.485 / 0.587 | 4.425 / 4.793 | 4.387–4.555 | – | – |
| Sponza | `gpu` | 0.190 / 0.290 | 3.846 / 4.260 | 3.829–3.875 | 0.013 + 0.006 | – |
| Sponza | `hiz` | 0.201 / 0.333 | 3.899 / 4.207 | 3.891–3.908 | 0.013 + 0.006 | 0.011 + 0.005 |
| Sponza | `predict` | 0.238 / 0.362 | 4.169 / 4.731 | 4.136–4.686 | 0.015 + 0.006 | 0.011 + 0.005 |
| Bistro | `reference` | 1.781 / 1.972 | 3.333 / 6.300 | 3.229–3.418 | – | – |
| Bistro | `legacy` | 1.653 / 1.881 | 2.764 / 5.122 | 2.703–4.771 | – | – |
| Bistro | `gpu` | 0.360 / 0.566 | 2.313 / 4.006 | 2.205–2.423 | 0.039 + 0.012 | – |
| Bistro | `hiz` | 0.365 / 0.509 | 2.342 / 3.879 | 2.255–3.751 | 0.039 + 0.012 | 0.034 + 0.006 |
| Bistro | `predict` | 0.511 / 0.686 | 2.598 / 4.160 | 2.359–2.606 | 0.041 + 0.012 | 0.036 + 0.006 |

The next table uses the final measured frame. Counts agreed across all three runs. Calls count Vulkan API invocations. Draws count nonempty indexed commands, and triangles include instance multiplicity before clipping. Shadow totals sum three independent tiles. A camera call can submit several visible commands or none.

| Scene | Mode | Camera calls / draws | Color triangles | Prepass draws / triangles | Shadow calls / draws | Shadow triangles |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Sponza | `reference` | 405 / 405 | 3,747,018 | 401 / 3,738,878 | 1,203 / 1,203 | 11,216,634 |
| Sponza | `legacy` | 405 / 405 | 3,747,018 | 401 / 3,738,878 | 789 / 789 | 8,463,532 |
| Sponza | `gpu` | 26 / 252 | 2,406,681 | 248 / 2,398,541 | 33 / 789 | 8,463,532 |
| Sponza | `hiz` | 26 / 205 | 2,277,522 | 248 / 2,398,541 | 33 / 789 | 8,463,532 |
| Sponza | `predict` | 26 / 205 | 2,277,522 | 202 / 2,269,384 | 33 / 789 | 8,463,532 |
| Bistro | `reference` | 1,591 / 1,591 | 2,829,226 | 1,591 / 2,829,226 | 4,773 / 4,773 | 8,487,678 |
| Bistro | `legacy` | 1,591 / 1,591 | 2,829,226 | 1,591 / 2,829,226 | 2,956 / 2,956 | 5,032,477 |
| Bistro | `gpu` | 33 / 945 | 1,627,687 | 945 / 1,627,687 | 90 / 2,956 | 5,032,477 |
| Bistro | `hiz` | 33 / 437 | 1,000,222 | 945 / 1,627,687 | 90 / 2,956 | 5,032,477 |
| Bistro | `predict` | 158 / 437 | 1,000,222 | 442 / 1,000,680 | 90 / 2,956 | 5,032,477 |

The GPU and CPU shadow tests selected the same ordinary casters. Sponza used 11 geometry pages and 28 distinct material records. Bistro used 12 pages and 132 records. In the fused temporal pass, opaque and masked surfaces share a pipeline. A separate prepass distinguishes masked runs, which increases the number of calls for Bistro in prediction mode.

GPU frustum selection reduced median CPU submission by 61% on Sponza and 78% on Bistro relative to `legacy`. Median GPU time fell 13% and 16% respectively. The Bistro timings varied substantially, especially for `legacy`. The current-depth retest removed another 508 Bistro color draws, but the second cull and packing passes cost time. The simple GPU mode had the lowest median of the three GPU modes on both fixed views. Automatic selection uses that mode on dense scenes and keeps the other depth modes opt-in.

### Image comparisons

For each scene and GPU mode, compare four camera pairs at 1280×720 with temporal AA and validation enabled. The 14,745,600 channels per comparison include alpha. Both `gpu` and `hiz` agreed exactly with the unculled reference on Sponza and Bistro. In `predict`, five Sponza channels differed by at most 0.0000611. Eighteen Bistro channels differed by at most 0.0001221. No value exceeded 0.001. A separate test moves an occluder away and checks that the uncovered mesh contributes immediately, even with two frames in flight. See [geometry regression tests](../tests/geometry_rendering.cpp).

Two additional comparisons matched exactly, covering individual material bindings and the depth pyramid at odd resolution with clustered lighting.

```powershell
.\build\win\render_bench.exe bistro --geometry gpu --no-indexed-textures --aa temporal --compare-geometry --size 640x360
.\build\win\render_bench.exe interior --geometry hiz --lights 96 --aa temporal --compare-geometry --size 641x361
```

### Animated casters

Use the offline replay to measure skinned instances, including off-camera shadows. Enable `--cascades` for three tiles. The default replay uses one tile. Replace `gpu` with each mode for the comparison.

```powershell
.\build\win\battlefield.exe --players 8192 --ticks 240 --seed 2026 --time 2 --fps 120 --scene dusk --camera breach --mode occlusion --profile-graph --frames 120 --warmup 24 --frames-in-flight 2 --aa temporal --no-validation --cascades --geometry gpu
```

One 800×450 run per mode on the same machine, 24 warmup and 120 measured frames. Each count is a per-frame median. The culling column sums GPU visibility and command generation within each frame before taking the median. It excludes depth reduction. Shadow objects include repeated selections across tiles.

| Mode | CPU p50 / p95 ms | GPU p50 / p95 ms | Culling ms | Camera calls / draws | Color triangles | Shadow calls / draws | Shadow objects | Shadow triangles |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `reference` | 0.4995 / 0.5802 | 2.423 / 2.608 | 0.000 | 37 / 37 | 2,440,605 | 93 / 93 | 24,651 | 2,070,018 |
| `legacy` | 0.4104 / 0.5630 | 1.830 / 1.994 | 0.160 | 37 / 37 | 970,277 | 93 / 93 | 24,651 | 2,070,018 |
| `gpu` | 0.4153 / 0.5218 | 1.722 / 1.897 | 0.052 | 15 / 37 | 970,277 | 27 / 93 | 21,170 | 1,793,069 |
| `hiz` | 0.5186 / 0.6464 | 2.007 / 2.263 | 0.081 | 15 / 37 | 970,277 | 27 / 93 | 21,170 | 1,793,069 |
| `predict` | 0.4470 / 0.5420 | 1.720 / 1.970 | 0.082 | 15 / 37 | 970,277 | 27 / 93 | 21,170 | 1,793,069 |
| `auto` | 0.5505 / 0.6403 | 1.905 / 2.142 | 0.052 | 15 / 37 | 970,277 | 27 / 93 | 21,170 | 1,793,069 |

The old instance path already rejected off-screen actors and actors hidden by the supplied walls. The new path also reduced shadow triangles by 13.4%. Camera and shadow calls dropped from 37 and 93 to 15 and 27 with the same number of nonempty commands. CPU submission was similar in `legacy` and `gpu`. The custom dusk surface bypasses depth rejection. Automatic selection produced the same counts as `gpu`. Timing variation between these two runs illustrates the limits of a single replay.

All three GPU modes matched the CPU visible actor count on 114 of 120 frames and retained one extra actor on the other six. The detailed LOD count was one higher in one frame. The GPU uses a conservative boundary margin. None of the 120 counts fell below the CPU count. Totals alone cannot verify individual actors. At 2.00, 2.45 and 2.95 seconds the PNGs matched the unculled reference byte for byte in all three GPU modes. For captures use the replay command above with a fresh `--capture FILE.png`, omitting `--profile-graph --frames 120 --warmup 24 --no-validation`. Adjust `--time` and `--geometry` for each image.

### Zoom and limits

```powershell
.\build\win\globe.exe --zoom-bench --profile-graph --aa temporal --no-validation --geometry auto
```

Two runs each of `legacy`, `gpu` and `auto` reached 5.47 m with 510 measured intervals per run. None reported a stalled descent or a frame over 33 ms. Five runs had a p95 between 13.94 and 14.08 ms. One automatic run had a p95 of 24.31 ms and a worst interval of 26.09 ms. Its repeat had a p95 of 14.07 ms. Earlier intermittent stalls during streaming and frame slot reuse remain open. These automated runs do not cover manual wheel input, other GPUs or other operating systems.

## Temporal rendering measurements

On Windows, start a moving view or the replay from the repository root.

```powershell
.\build\win\render_bench.exe sponza --lights 256 --animate-lights --aa temporal --no-validation
.\build\win\render_bench.exe bistro --taa-view rejection
.\build\win\globe.exe --aa temporal --no-validation
.\build\win\battlefield.exe --players 8192 --ticks 240 --seed 2026 --time 2 --fps 120 --scene dusk --camera breach --mode occlusion --aa temporal
```

- `--aa temporal` enables jitter, reprojection and history rejection. `--aa spatial` uses the original single-frame filter. `--aa off` and `--no-aa` disable both. `--scale 0.75` renders at three quarters of each output dimension and presents at native resolution. The supported range is 0.5 to 1.
- `--taa-view motion` shows displacement from the last accepted submission. `rejection` shows where the filter uses current samples alone. `weight` shows how much history survives clipping. `color` is the normal display. See the [diagnostic key](../engine/renderer/README.md#inspecting-reprojection).
- Interactive `render_bench`, `globe` and offline `battlefield` replay start in temporal mode. In the benchmark viewer and globe press **T** to compare spatial and temporal AA and **V** to cycle the four views. The offline replay keeps its shading shortcuts. The engine API, ordinary timing runs, previews and single captures keep spatial AA by default. A diagnostic view enables temporal AA unless a conflicting mode is specified.
- `--motion-study NEW_DIR` uses temporal AA by default. It saves 17 PNGs over 109 submissions with a repeatable camera and reports average motion in output pixels and the fraction of rejected history. These readbacks force waits. Keep them separate from timings and choose a fresh directory for each run.
- `--stability-study NEW_DIR` captures every frame through two turns, two translations and their stops. Use `--stability-study -` for the temporal readback check without writing PNGs.
- `--stability-reference NEW_DIR` renders a 64-sample reference at each distinct pose of that study. Use the color view, temporal AA, native scale and fixed lights.

### Benchmark flicker regression

The lighting comparisons use fixed views. The interactive benchmark also needs tests for shimmer, stale pixels and detail lost during motion. Run these commands from the repository root in a Visual Studio Developer PowerShell. Reconfigure after installing assets so CTest can register the cameras it finds.

```powershell
cmake --build build/win --target render_bench temporal_score temporal_quality_test temporal_rendering_test
ctest --test-dir build/win -L stability --output-on-failure
.\build\win\render_bench.exe sponza --view 2 --aa temporal
```

The [desktop checks](../tests/CMakeLists.txt) use the [camera list](../tools/temporal_cases.json) shared with the review tool and run both input routes through every installed camera with temporal AA, clustered lighting and soft local shadows where lights are present. With the complete asset set, there are 16 camera tests. The other checks use [generated slats](../tests/temporal_quality.cpp), [reprojection scenes](../tests/temporal_rendering.cpp) under two geometry paths and [generated PNGs](../tests/temporal_review_tool.py) for the scorer. Only the last runs without a desktop. No test downloads models.

Each camera starts both routes at the same saved pose. Each route warms up for 48 submissions, holds the starting view for 16 frames, turns for 12 and translates for 12. The camera stops for 24 frames without clearing history, then holds for eight more. A single history reset separates the routes.

- **Fine steps** (`frame-*.png`) turn a quarter pixel at screen center per step, then move along world Z by one millisecond of fly speed. That is 4 mm on the large scenes and 0.01 mm on the 2 cm BoomBox.
- **Fly camera** (`controls-*.png`) applies one mouse count per step, then holds **D** at 60 Hz using the interactive controller.

The quick check requires zero changes in the resolved RGB values for each of the 44 settled frame pairs and a visible response to all 48 movement steps. It detects a frozen image and instability at rest. Measuring shimmer during motion requires a reference at the same pose.

#### Capture a comparison

The [review tool](../tools/temporal_review.py) accepts any subset of the nine presets via `--scene`. Omit that option to test every preset. It requires all selected assets. Use fresh output directories for captures and keep the benchmark windows visible. The full two-build comparison below used 5,408 PNGs and about 4.4 GiB at 1280 × 720. Use `--scene interior` for a shorter run.

```powershell
$run = "build/benchmarks/temporal-$(Get-Date -Format yyyyMMdd-HHmmss)"
python -B tools/temporal_review.py --bin build/win --capture --output $run
Start-Process "$run/review.html"
```

This first run compares spatial and temporal AA. A static spatial frame can have zero changes as soon as the camera stops, so the report can flag higher counts while temporal AA converges. Use `--strict` for comparisons with a prior temporal build. For a build-to-build comparison, keep that directory, rebuild the engine and run the following. It uses the temporal frames from the first run as the baseline. Leave both directories in place for the viewer.

```powershell
$next = "${run}-updated"
python -B tools/temporal_review.py --bin build/win --capture --baseline $run --output $next --strict
Start-Process "$next/review.html"
```

Omit `--capture` to score a saved recording again without the GPU. Pass the same `--baseline` and `--scene` selections. Use `--label` for a build name. The offline viewer plays the baseline, updated image and reference together. Select a hotspot or click the frame map to magnify a detail. Click the value for the largest change to center it, then step back one frame. The arrow buttons cross action boundaries so the first frame of a turn, move or stop can be compared with the preceding frame. The CSV contains the per-action counts, errors, gradient ratio and peak coordinates.

To repeat the frame-change checks in three other configurations, use the following command. It saves logs without screenshots. One run uses conventional texture bindings and one frame in flight. The second runs at 75% scale. The third animates 64 local lights, so every fixed pair must also change.

```powershell
python -B tools/temporal_review.py --bin build/win --check-modes --output "${run}-modes"
```

#### Measuring motion

`--stability-study NEW_DIR` saves 144 displayed frames. `--stability-reference NEW_DIR` renders the starting pose and each of the 24 moving poses on each route, for 50 references per camera. At a fixed pose it averages an 8 × 8 grid of subpixel centers after the scene tone curve in display-linear RGB. Reprojection, clipping and presentation sharpening are disabled. The scene, lighting and camera must stay fixed for the 64 submissions. The [renderer guide](../engine/renderer/README.md#inspecting-reprojection) explains the API. This reference measures sampling and reconstruction in the raster renderer. Use the [path tracer](#reference-path-tracing-measurements) for lighting accuracy.

The [scorer](../tools/temporal_score.cpp) computes brightness as (R + 2G + B) / 4 on 8-bit channels. For each pixel, it subtracts the reference at the matching pose from the displayed brightness. A jump is the absolute change in that signed error across a frame pair. This removes genuine motion from the score. Counts exclude a two-pixel border and include each pixel each time it jumps. There are 11 pairs within each turn and translation. The first transition into each action is recorded separately in `first_over24`. The comparison checks the first step into the final hold. The CSV tracks RMS image error and RMS gradient relative to the reference to help identify a smoother but blurrier result.

The color and edge panel covers all 12 steps of a turn or translation, including its first step. The RGB counts use the largest absolute change in signed error across the three color channels at each pixel. This catches flashes that have little effect on brightness.

The edge check looks for old brightness values left behind after a change. Start a check when the reference brightness moves by more than 48 levels. Keep that sample if the next two references both stay within six levels of the new value. In the CSV, `edge_samples` counts eligible samples. For `edge24` or `edge48`, the displayed error must point toward the old value and exceed the threshold on all three frames. The peak is the largest of these three-frame minimums. Click it to open the initiating frame. Step forward twice to inspect the result, even when that crosses a turn, move or stop boundary.

`edge24_moving` counts the subset with all three frames in motion. `edge24_flat` counts the subset with at most 12 levels between the lightest and darkest pixels in the final 3 × 3 reference neighborhood. These overlap. Fine geometry or a difference in edge sharpness can also produce a persistent error. A dot beside a motion count marks a rise in any of `edge24`, `edge48`, `edge24_moving` or `edge24_flat`. Hover over the dot or expand **Color and persistent edge errors** to see which counts increased.

A changed settled image, a missed movement step, mismatched inputs or a missing image fails the check. `--strict` checks each turn, translation and stop independently. It fails if the brightness jump count above 24 or 96 levels rises, or if the first step has more jumps above 24. For turns and translations it also fails on higher RMS change in brightness error or higher RGB jump counts above 24 or 96. Persistent edge errors are flagged for inspection. During the 24 frames of convergence, inspect the RMS change alongside the jump counts and final image error. Review small differences across machines before interpreting them.

#### Cause and checks

At `65f1d8b` a single alpha-tested or blended draw disabled rigid coverage for the whole scene. The interior had 89 cutouts among 2,062 matching draws. The exterior had 235 among 1,591, and Sponza had four translucent draws among 405. Jitter alternated which surface occupied one pixel. Rejection then exposed individual samples, and neighborhood clipping removed bright details when the next phase missed them. A distant table highlight at (1085, 348) changed by 154 display levels in one frame.

All four local shadow maps stayed cached across the stationary frames. Disabling local shadows reproduced the flashes. With point emitters and no local maps, all 17 original motion-study PNGs matched between `10f9b79` and `65f1d8b`. Forcing the old rigid branch in the verified fixed interior reduced full-frame brightness jumps above 24 from 8,112 to 544 over 15 pairs. The [updated resolve](../engine/renderer/README.md#distant-subpixel-coverage) also treats missing subpixel details, stationary accumulation and foreground motion separately.

#### Measurements across all presets

These runs used the Windows Release build on an RTX 4070 SUPER with driver 596.49, 1280 × 720 at native scale. Both builds used the same camera paths, clustered lighting and soft shadows with a 0.08 m source radius and 48 samples. The comparison used the renderer at `65f1d8b` with the same replay driver. Both builds reported matching mean motion for all 768 steps. Only the interior has local emitters in these default lighting setups. Motion was scripted at a fixed step. These runs do not measure frame pacing.

The earlier build changed on 704 of 704 settled pairs. The update changed on zero. All 768 movement steps produced a changed image in both builds. A changed pair can be as small as a single channel changing value. Use the brightness thresholds below to judge the scale of the changes.

Each entry counts changes in signed brightness error above 24 levels, before → after, across 11 frame pairs. The fine translation follows world Z. The fly-camera translation is a strafe.

| Camera | Fine turn | Fine translation | Fly turn | Fly strafe |
| --- | ---: | ---: | ---: | ---: |
| Bistro interior | 20,461 → 2,217 | 31,878 → 11,780 | 30,865 → 10,766 | 52,377 → 33,996 |
| Bistro exterior | 58,505 → 20,283 | 18,166 → 4,983 | 99,732 → 60,298 | 160,262 → 112,055 |
| Sponza 1 | 15,337 → 1,223 | 13,352 → 7,899 | 24,836 → 8,725 | 29,363 → 20,225 |
| Sponza 2 | 19,179 → 1,532 | 17,011 → 11,017 | 23,947 → 6,045 | 30,855 → 21,565 |
| Sponza 3 | 4,056 → 548 | 4,937 → 3,946 | 7,659 → 4,663 | 7,310 → 5,291 |
| Sponza 4 | 13,577 → 1,433 | 11,513 → 7,812 | 17,219 → 5,049 | 21,710 → 16,822 |
| Sponza 5 | 12,745 → 3,085 | 12,711 → 8,487 | 17,742 → 7,940 | 15,845 → 11,704 |
| Sponza 6 | 14,473 → 621 | 18,567 → 13,654 | 19,799 → 4,323 | 22,922 → 13,948 |
| Flight Helmet | 3,244 → 1,076 | 1,214 → 149 | 7,783 → 4,469 | 14,493 → 8,378 |
| BoomBox | 9,570 → 2,491 | 3,597 → 2,690 | 22,776 → 15,407 | 25,829 → 20,747 |
| Spheres, silver | 15,274 → 463 | 187 → 13 | 21,564 → 3,532 | 28,689 → 15,813 |
| Spheres, gold | 10,756 → 583 | 179 → 124 | 21,434 → 3,305 | 28,663 → 14,693 |
| Spheres, both grids | 3,992 → 982 | 1,746 → 43 | 10,302 → 5,491 | 48,804 → 23,466 |
| Normal map | 995 → 418 | 497 → 35 | 2,785 → 886 | 19,841 → 10,743 |
| Mirrored tangents | 743 → 34 | 89 → 53 | 2,104 → 845 | 23,892 → 12,580 |
| Texture coordinates | 2,341 → 1,283 | 1,168 → 472 | 4,441 → 2,931 | 8,580 → 5,383 |

The total over the 64 moving clips fell from 1,216,483 to 603,513. Jumps above 96 fell from 12,126 to 1,218. The RMS change in brightness error fell from 2.62 to 2.10. Each turn and translation had fewer jumps above 24 and lower RMS variation. No clip had more jumps above 96. Across all first steps into turns and translations, the count above 24 fell from 82,688 to 36,694.

The largest remaining errors occur during the exterior strafe at fine railings, narrow highlights and newly exposed edges. This route still has 112,055 jumps above 24 and 339 above 96. RMS gradient across all motion clips ranged from 92.7% to 101.4% of the reference. RMS image error fell from 2.068 to 1.775 levels overall. It rose on eight material-chart clips by up to 0.096 levels despite their lower variation. Inspect the mirrored tangents, normal maps, small checker patterns and the view with both sphere grids.

The initial Bistro fix left 12 motion clips with at least one higher count or higher variation than the comparison build. The extra cameras identified three causes.

- The silver and gold sphere views put the grids near the far plane. The original coverage rule excluded the last fifth of the depth range. A bound on camera translation, rotation and clip-plane movement restored stable coverage. The [slat test](../tests/temporal_rendering.cpp) rejected six of 24 samples before the bound and zero afterwards. It also checks that geometry leaving the far plane exposes clean sky.
- On Sponza camera 2, translucent surfaces and the wall behind them can travel together even at different depths. Matching screen motion and allowing mixed coverage during rotation brought changes above 96 on the fine turn from 87 to 0. The test separates a glass pane from the wall and from sky to verify rejection when the layers diverge.
- On the texture charts, retaining thin silhouettes equally strongly across an ordinary surface carried colors too far during a turn. The filter now checks the central history taps and tightens the bounds on single-surface pixels.

The first 24 frames after stopping let the filter converge. With the initial stationary filter, five stops had more jumps above 24 than the earlier build. Balancing the eight jitter phases and limiting each update to an eighth of the difference brought the count across all 32 stops from 218,968 to 1,041 over 23 pairs per stop. No stop had a higher count. The first stopped frame, counted separately, went from 12,982 to 14. No jump above 96 remained within the 23 pairs. Overall RMS change fell from 1.024 to 0.318 levels. It rose in 13 of the stops by at most 0.059 levels. RMS image error improved in every final hold. At the starting pose it rose on three charts by at most 0.094 levels.

On the generated slats, the new weighting reduced RMS variation while stopping from 0.0181 to 0.0129 after a 0.25 pixel step and from 0.0182 to 0.0130 after a 6.25 pixel step. Final contrast was 93.6% and 93.8% of integrated coverage respectively. Each hold had zero variation. The test also requires the held frame to have lower error than the pan.

The one-frame, conventional-texture run and the 75% render scale run each changed on zero of 704 settled pairs. With 64 lights moving, all 704 changed. All three configurations responded to 768 of 768 movement steps. These checks measure responsiveness and stability. They do not compare image error for those settings.

Across 768 movement steps, the number of pixels with a jump above 24 in any color channel fell from 2,168,293 to 1,101,806. Jumps above 96 fell from 26,238 to 3,102. Every motion clip had fewer RGB jumps above 24.

#### Errors that persist over three frames

The following checks use the same saved images. The second row includes windows starting on either of the final two movement steps.

| Camera during the check | Eligible samples | Above 24 before → after | Above 48 before → after |
| --- | ---: | ---: | ---: |
| Moving for all three frames | 1,484,573 | 165 → 229 | 34 → 18 |
| Reaches the stop | 663,627 | 7,715 → 4,298 | 2,897 → 559 |
| Total | 2,148,200 | 7,880 → 4,527 | 2,931 → 577 |

Thirteen of the 64 clips had more persistent errors above 24. Four further Sponza clips had fewer above 24 but more above 48. Another two Bistro clips had more on flat areas. The viewer flags all 19 clips. Among the 1,490,734 samples that ended on locally flat areas, the count rose from zero to 14. Two were on the Bistro exterior sign while turning. The remaining 12 were near an interior lamp and exterior wall at the stop. None on flat areas exceeded 48 throughout. Check those edges in the viewer before increasing history reuse. The higher counts during continuous motion warrant attention even though the larger errors and stop totals improved.

The [wall regression](../tests/temporal_rendering.cpp) starts at rest, strafes in both directions and checks the background 3–27 pixels behind a bright edge. A previous trial left a peak red channel of 0.294. The final run measured 0.000418 in linear display color. The interior strafe check counts pixels more than 24 levels above the reference in strips 6–27 pixels behind each of four pendant lights. The earlier build had 35, the discarded trial had 325 and this run had 18.

#### Cost of the temporal change

A local timing driver used the interior lighting above, `--benchmark --profile-graph --aa temporal --no-validation`, and no readbacks. It either kept the camera fixed or added 0.00028 rad yaw and 4 mm along Z each frame. Each run measured 120 frames after 30 warmups. The ranges span two runs per build with the order reversed, in milliseconds at the median.

| Measurement | Before | After |
| --- | ---: | ---: |
| Moving GPU temporal pass | 0.122 | 0.169 |
| Moving CPU preparation | 0.267–0.270 | 0.311–0.313 |
| Moving GPU frame | 6.909–6.991 | 7.092–7.121 |
| Settled GPU temporal pass | 0.075 | 0.029 |
| Settled CPU preparation | 0.280–0.372 | 0.328–0.463 |
| Settled GPU frame | 6.586–6.590 | 6.401–6.510 |

Checking material and light inputs adds CPU work. The renderer reuses the existing history images. Both builds reported 782,966,112 live renderer bytes.

#### Frame intervals across all cameras

The short interior runs had one interval above 33 ms in 240 stationary frames on the earlier build and 12 on the update. To check whether this repeated, a longer local run covered all 16 cameras with both builds. It used the same benchmark flags, two frames in flight and FIFO presentation. Each build started with 48 warmups per camera, then 240 fixed frames, 240 moving frames, 32 frames after stopping and 240 held frames. The camera turned by 0.00028 radians and moved along Z by a millisecond of fly speed per step, reversing after 120 steps. The order of the two builds alternated between cameras.

The table shows medians in GPU milliseconds for each phase, before → after. The last column counts gaps above 33 ms between returns from `render` across all 752 frames per build. These gaps include CPU waits and do not measure when the monitor displayed each image.

| Camera | Fixed temporal pass | Moving temporal pass | Moving GPU frame | Gaps above 33 ms |
| --- | ---: | ---: | ---: | ---: |
| Bistro interior | 0.075 → 0.029 | 0.121 → 0.169 | 6.984 → 6.936 | 7 → 15 |
| Bistro exterior | 0.117 → 0.053 | 0.239 → 0.361 | 4.161 → 4.324 | 0 → 0 |
| Sponza 1 | 0.128 → 0.044 | 0.251 → 0.349 | 4.192 → 4.427 | 0 → 0 |
| Sponza 2 | 0.123 → 0.040 | 0.224 → 0.294 | 4.295 → 4.592 | 0 → 0 |
| Sponza 3 | 0.140 → 0.048 | 0.298 → 0.432 | 4.080 → 4.351 | 0 → 0 |
| Sponza 4 | 0.124 → 0.039 | 0.235 → 0.325 | 4.400 → 4.466 | 0 → 0 |
| Sponza 5 | 0.148 → 0.048 | 0.315 → 0.444 | 4.133 → 4.289 | 0 → 0 |
| Sponza 6 | 0.135 → 0.041 | 0.260 → 0.345 | 4.339 → 4.372 | 0 → 0 |
| Flight Helmet | 0.224 → 0.084 | 0.755 → 1.069 | 3.067 → 3.380 | 0 → 0 |
| BoomBox | 0.228 → 0.078 | 1.016 → 1.294 | 3.464 → 3.361 | 0 → 0 |
| Silver spheres | 0.166 → 0.028 | 0.613 → 0.752 | 3.430 → 3.424 | 0 → 0 |
| Gold spheres | 0.066 → 0.064 | 0.604 → 0.789 | 3.368 → 3.491 | 0 → 0 |
| Both sphere grids | 0.161 → 0.031 | 0.562 → 0.728 | 3.372 → 3.456 | 0 → 0 |
| Normal map | 0.064 → 0.084 | 0.645 → 1.126 | 2.152 → 3.220 | 0 → 0 |
| Mirrored tangents | 0.063 → 0.025 | 0.668 → 1.059 | 2.086 → 2.503 | 0 → 0 |
| Texture coordinates | 0.063 → 0.024 | 0.761 → 0.988 | 2.525 → 2.329 | 0 → 0 |

The moving temporal pass cost an extra 0.048–0.481 ms across the cameras, with a median increase of 0.136 ms. The normal map chart had the largest increase in both the temporal pass and the whole GPU frame. These results are a single pair per view with variable GPU clocks. The rest of the frame can change in cost between runs.

None of the 7,680 moving intervals exceeded 33 ms. The longest was 23.24 ms on the earlier build and 21.17 ms on the update. The longer gaps occurred in the Bistro interior while stationary. Repeating that view in reverse build order gave eight more gaps on the earlier build and none on the update, for 15 in 1,504 frames on each. All 30 involved at least 32 ms waiting for a frame slot. The GPU submissions being retired took under 7.2 ms. A separate spatial AA control also had intermittent waits on the earlier build. The cause of these waits remains open.

### Distant trees on the globe

Use the same seed and level-8 land cell to return to the same walking view. `--walk-cell` chooses a dry spot in the cell and implies `--walk`. It keeps the interactive grid even with `--preview`. Try the low savanna and the temperate forest, then omit `--live-probes` for the control. Press **V** to inspect rejection and **T** to compare against spatial AA.

```powershell
.\build\win\globe.exe --seed 37 --walk-cell 304808 --live-probes
.\build\win\globe.exe --seed 37 --walk-cell 399930 --live-probes
ctest --test-dir build/win -R '^(temporal_quality_test|temporal_rendering_test|geometry_motion_test|planet_view_test)$' --output-on-failure
```

The stationary savanna flickered equally with live probes enabled and disabled. With the original temporal filter, one jitter phase discarded 95.5% of history just below the trees (rows 246–255). Jitter moved the ground sample along the surface and alternated the apparent coverage of thin trunks against the sky. The [renderer guide](../engine/renderer/README.md#distant-subpixel-coverage) describes the two corrections.

A local replay on an RTX 4070 SUPER recorded 16 consecutive 1280×800 frames after 48 warmup frames at cell 304808 with live probes and frozen sky and water clocks. These are measurements of the full-width ten-row strip at y = 236–245, in 8-bit display brightness levels. The first pair of columns measures RMS image error. The second measures RMS change in that error between consecutive frames, so genuine image motion is subtracted. Lower is better.

| Camera | Error before | Error after | Flicker before | Flicker after |
| --- | ---: | ---: | ---: | ---: |
| Still | 13.27 | 7.09 | 12.46 | 1.50 |
| Turn 0.0004 rad/frame | 13.51 | 10.75 | 16.22 | 10.88 |
| Turn 0.003 rad/frame | 13.76 | 10.65 | 18.66 | 13.52 |
| Sidestep 0.065 m/frame | 14.10 | 10.65 | 16.06 | 11.29 |

The diagnostic build sampled an 8×8 grid at the fixed pose and a 4×4 grid at each moving pose without temporal filtering. It averaged linearized brightness from the PNGs and encoded the reference back to display levels. These are short camera comparisons, with residual shimmer in motion. The interactive commands start at the corresponding views. They do not generate the reference sequences.

Over a wider stationary strip (rows 215–257), RMS frame change fell from 7.01 to 1.16 in savanna and 4.32 to 0.52 in forest, with the same result to two decimals with probes off. The boreal forest (cell 100467) fell from 4.09 to 0.49 and rainforest (481681) from 2.70 to 0.40 over 12 frames with probes off. The [generated forest test](../tests/planet_view.cpp) separately checks a full jitter cycle on a smaller level-6 planet, with live probes when available. The [motion tests](../tests/temporal_rendering.cpp) check grazing depth, a newly exposed pixel next to a depth step, a sidestep and a removed occluder.

### Repeat the image comparison

```powershell
$run = ".\build\benchmarks\temporal\$(Get-Date -Format yyyyMMdd-HHmmss)"
foreach ($aa in 'spatial','temporal') {
    .\build\win\render_bench.exe bistro --aa $aa --motion-study "$run\bistro-$aa"
    .\build\win\render_bench.exe sponza --lights 64 --aa $aa --motion-study "$run\sponza-$aa"
}
.\build\win\render_bench.exe sponza --lights 64 --taa-view motion --motion-study "$run\motion"
.\build\win\render_bench.exe sponza --lights 64 --taa-view rejection --motion-study "$run\rejection"
ctest --test-dir build\win -R 'temporal_' -V
```

The camera holds still through frame 31. Frames 32–79 turn by about a quarter pixel per frame at the center. Frames 80–91 turn by 0.04 radians per frame. At frame 92 the camera cuts back to the start and calls `reset_history()`. Frames 93–108 hold still again. Use the window grilles, Bistro sign brackets and Sponza arch edges to judge shimmer and detail. Watch the newly exposed edges after the fast turn and the first image after the cut. Adding `--animate-lights` also moves the lights in fixed increments of 1/60 second.

Stage 4 measurements used the Windows Release working tree based on `006d6da`, MSVC 19.44, an RTX 4070 SUPER and NVIDIA 596.49. The scene comparisons use view 1 at 1280×720, full render scale, regular shadows, Bistro's original lights and 64 stationary local lights in Sponza. The [coverage test](../tests/temporal_quality.cpp) provides a separate reference with known geometry.

| 320×200 slanted fence | RMS coverage error | RMS change in error | Contrast / reference |
| --- | ---: | ---: | ---: |
| Static, spatial | 0.1043 | 0 | 0.988 |
| Static, temporal | 0.0456 | 0.0137 | 0.987 |
| Pan, spatial | 0.1043 | 0.1399 | 0.988 |
| Pan, temporal | 0.0865 | 0.0872 | 0.916 |

Slats are 1.15 pixels wide with a 4.75-pixel pitch and a slope of 0.38. The reference integrates the horizontal intersection at 16 vertical midpoints per pixel. The test decodes captured sRGB into linear display values and excludes the outer border. After 16 warmup frames it measures eight static frames and 16 frames moving 0.25 pixels at a time. The second metric compares consecutive signed errors to remove the expected change in coverage. Contrast is RMS around the reference mean divided by the same measure on the reference. Temporal filtering reduced moving coverage error by 17% and changes in that error by 38%. Jitter still introduces some variation with a stationary camera.

| Scene | AA | Static change | Pan change | Pan variation | Pan edge contrast |
| --- | --- | ---: | ---: | ---: | ---: |
| Sponza | Spatial | 0 | 4.586 | 3.100 | 5.392 |
| Sponza | Temporal | 1.436 | 3.890 | 2.090 | 4.940 |
| Bistro | Spatial | 0 | 7.038 | 5.104 | 5.132 |
| Bistro | Temporal | 1.736 | 5.493 | 3.111 | 4.543 |

For these scenes the units are 8-bit luma values, weighted 0.2126 R + 0.7152 G + 0.0722 B on the PNG channels. Change is the RMS interframe difference at 23–24 or 37–38. Variation averages the two RMS differences of the middle frame from its two neighbors' mean using frames 37–40. Edge contrast uses absolute horizontal and vertical neighbor differences at frame 38, summed over pixels with both neighbors and divided by twice the pixel count. Real movement also contributes to these image differences. The variation fell by 33% in Sponza and 39% in Bistro, retaining 92% and 89% of the respective spatial edge contrast.

Sponza rejected 1.22% of history on frame 38 and 6.09% on frame 80. Bistro rejected 0.33% and 5.51%. Both rejected 100% on the cut. Frame 92 matched the spatial capture byte for byte in each scene. All 34 temporal PNGs matched between two slots without validation and one slot with synchronization validation. All 15 default spatial previews also matched the Stage 2 controls.

The [reprojection test](../tests/temporal_rendering.cpp) measures velocities after shuffling the actor, model and joint-palette tables through five submission modes. It verifies the actual color uncovered by a moving foreground, self-occlusion, LOD changes, explicit teleports, procedural vertex positions, independent transparency, a moving camera, custom HDR history, changing internal resolution and retry after failed submission. It also compares clustered, all-lights and single-pass HDR at all eight jitter positions with 96 local lights at 0.615 render scale. [Transient storage checks](../tests/graph_storage.cpp) keep a fixed-size depth image alive as other attachments change size.

### Frame cost

```powershell
foreach ($aa in 'spatial','temporal') {
    .\build\win\render_bench.exe bistro --aa $aa --benchmark --frames-in-flight 2 --no-validation
    .\build\win\render_bench.exe sponza --lights 256 --animate-lights --aa $aa --benchmark --frames-in-flight 2 --no-validation
    .\build\win\battlefield.exe --players 8192 --ticks 240 --seed 2026 --time 2 --fps 120 --scene dusk --camera breach --mode occlusion --benchmark --frames 180 --warmup 24 --frames-in-flight 2 --no-validation --aa $aa
    .\build\win\globe.exe --zoom-bench --gpu-timing --frames-in-flight 2 --no-validation --aa $aa
}
```

Each pair ran three times, reversing the order on the second pair. These are medians of per-launch percentiles in milliseconds, with the maximum across all launches in the last column. Validation was disabled. Both fixed scenes used 30 warmup and 120 measured frames. Sponza's timing run used **256 animated lights**. The 800×450 battlefield replay used 24 warmup and 180 measured frames, with samples 1/120 second apart.

| Scene | AA | GPU p50 | GPU p95 | GPU p99 | CPU prep p50 | CPU record p50 | Frame p50 | Frame p95 | Frame p99 | Worst frame |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro | Spatial | 1.994 | 4.112 | 4.132 | 0.001 | 1.201 | 13.30 | 13.66 | 13.90 | 15.59 |
| Bistro | Temporal | 2.682 | 5.062 | 5.078 | 0.057 | 1.438 | 13.32 | 13.71 | 13.96 | 15.88 |
| Sponza | Spatial | 4.458 | 4.928 | 4.941 | 0.001 | 0.424 | 13.34 | 13.80 | 13.96 | 15.55 |
| Sponza | Temporal | 4.639 | 5.130 | 5.147 | 0.018 | 0.441 | 13.34 | 13.77 | 13.92 | 15.54 |
| Battlefield | Spatial | 0.737 | 2.083 | 2.193 | 0.061 | 0.062 | 13.34 | 13.66 | 15.86 | 27.48 |
| Battlefield | Temporal | 1.310 | 2.289 | 2.393 | 0.278 | 0.072 | 13.34 | 13.55 | 13.96 | 14.46 |

The fixed views measure time between successive render returns. Battlefield measures from poll through render return. One spatial battlefield launch had a median of 2.15 ms and a maximum of 27.48 ms. Presentation pacing varied. The CPU preparation timer includes motion records, completed profiling data and instance setup. The extra live Vulkan buffer and image allocations with temporal AA were 60.3 MiB in Bistro, 61.9 MiB in Sponza and 26.0 MiB in Battlefield. This excludes driver internals and the swapchain. The replay's visible and detailed instance counts agreed with the CPU reference on all 1,080 measured frames. The renderer made zero additional Vulkan memory allocations during the measured loops.

### Pass costs and render scale

Replace `--benchmark` with `--profile-graph` in the fixed views. These are separate single-launch GPU medians in milliseconds, with pass markers and counters enabled. A dash indicates an absent pass. Presentation here is the fullscreen temporal presentation shader.

| Scene | AA | Scale | Depth | Depth and motion | Scene pass | Spatial AA | Temporal AA | Presentation | GPU total |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro | Spatial | 1 | — | — | 1.000 | 0.027 | — | — | 1.994 |
| Bistro | Temporal | 1 | — | 0.809 | 0.814 | — | 0.070 | 0.009 | 2.686 |
| Bistro | Temporal | 0.75 | — | 0.788 | 0.781 | — | 0.070 | 0.009 | 2.627 |
| Sponza | Spatial | 1 | 0.895 | — | 1.497 | 0.043 | — | — | 4.462 |
| Sponza | Temporal | 1 | — | 0.937 | 1.451 | — | 0.100 | 0.011 | 4.600 |
| Sponza | Temporal | 0.75 | — | 1.129 | 1.301 | — | 0.104 | 0.012 | 4.835 |

Sponza already needed camera depth for the light grid. Writing velocity in the same pass added little cost there. Bistro had no camera prepass with spatial AA and took a larger hit. At 0.75 scale the internal size was 960×540. The output history, temporal shader and 2048×2048 shadow atlas stayed at their original dimensions. The lower scale saved memory but gave no consistent improvement in total time. The table omits other work including shadows, lighting, transparency and resolve. Pass percentiles do not sum to a total.

### Zoom route with temporal AA

The 1280×800 globe route used seed 37 and 510 samples after 30 warmup frames per launch. All six ordinary GPU-timed runs reached 5.47 m with no stalled descent frames or frame intervals over 33 ms.

| AA | Frame p50 | p95 | p99 | Worst frame | GPU p50 | Peak renderer allocations |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Spatial | 13.34 ms | 14.00 ms | 14.63 ms | 16.70 ms | 4.93 ms | 479.2 MiB |
| Temporal | 13.33 ms | 14.02 ms | 14.43 ms | 15.10 ms | 4.93 ms | 543.3 MiB |

A separate temporal run with `--profile-graph` reached 25.86 ms on its worst frame. The longest GPU interval was 25.18 ms, including 23.36 ms after uploads and before the first pass. This instrumented run had different pacing. The measurements cannot rule out the earlier [intermittent slot waits and terrain streaming spikes](#pass-timing-and-image-storage). A further temporal zoom at 0.75 scale with synchronization validation completed without a reported validation issue.

The captures and logs stay local under `build/benchmarks/temporal/`. Use `ordinary-*` and `army_perf_final*` for timing, `*_final.log` for pass profiles, `zoom_*` for streaming and `*_quality4`, `*_spatial` and `*_one4` for the image studies. These results describe one Windows system. Check image quality and cost again on other hardware.

## Clustered forward measurements

Stage 3 assigns local lights on the GPU. Run these commands from the repository root to try moving lights, compare fixed views and force list overflow.

```powershell
.\build\win\render_bench.exe bistro --lights 256 --animate-lights --no-validation
.\build\win\render_bench.exe bistro --lights 1024 --light-mode clustered --profile-graph --compare-lights --no-validation
.\build\win\render_bench.exe bistro --lights 1024 --light-mode all --profile-graph --no-validation
.\build\win\render_bench.exe sponza --lights 512 --animate-lights --profile-graph --compare-lights --no-validation
.\build\win\render_bench.exe helmet --size 400x230 --lights 1088 --overlap --profile-graph --compare-lights
ctest --test-dir build\win -R "cluster_|graph_history|material_pixels|project_material|asset_package" --output-on-failure
```

- **L** toggles clustered and all-lights shading during flight. The generated lights stay anchored to the selected asset camera as you move. Use a fixed camera and stationary lights to compare images.
- `--lights N` replaces authored local lights with a deterministic [test distribution](../tools/bench_lights.h). Every fourth source is a spotlight. Positions follow repeatable sequences distributed through the view. `--overlap` gathers the lights near the center and expands their ranges. `--animate-lights` moves sources and rotates beams with elapsed time in flight or a fixed 1/60 second step in a benchmark. Without `--lights`, a model supplied by file path uses its own active point lights and spotlights unless `--studio` is set.
- `--light-mode auto` is the default. It uses clustered shading from 32 finite local lights. `clustered` forces GPU assignment. `all` evaluates every light with the same built-in depth prepass. `single` evaluates every light in a single depth-writing scene pass. See [depth and overflow behavior](../engine/renderer/README.md#clustered-forward-rendering).
- `--compare-lights` renders a clustered and an all-lights frame with identical inputs. It reads the RGBA16F targets before tone mapping, AA or UI and fails for nonfinite values or absolute error above **0.001 in any channel**. Without timing it runs just the comparison unless a PNG was also requested. With timing the pair follows the measured samples, using the final light positions. With a preview the comparison follows the PNG. The comparison does not contribute to timing. The comparison pair uses the same unjittered projection even after a temporal timing run.
- `--profile-graph` measures the prepass, reduction, assignment, counter copy and scene separately. The scene includes geometry, materials, lighting and transparency. Counts arrive with their completed submission. Use ordinary `--benchmark` to omit the diagnostic copy and extra pass markers.

### Results with 1,024 lights

Windows Release working tree based on `43e43ab`, MSVC 19.44, RTX 4070 SUPER, NVIDIA 596.49. Both scenes use view 1 at 1280×720, two frames in flight, normal shadows, spatial AA, 768 generated points and 256 spots. Timing runs disable Vulkan validation. Each launch warms up for 30 frames and measures 120. The following graph profiles use four pairs per scene, alternating which mode ran first. Times are milliseconds. Percentiles are the medians of the per-launch nearest-rank percentiles. Worst is the largest sample across launches.

| Scene | Mode | GPU p50 | GPU p95 | GPU p99 | CPU record p50 | Frame p50 | Frame p95 | Frame p99 | Worst frame |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro exterior | All | 9.990 | 10.492 | 11.288 | 1.491 | 12.092 | 16.677 | 17.230 | 20.048 |
| Bistro exterior | Clustered | 4.634 | 4.999 | 5.181 | 1.408 | 13.335 | 13.919 | 14.222 | 14.621 |
| Sponza | All | 14.911 | 17.088 | 17.999 | 0.470 | 14.910 | 17.230 | 17.934 | 18.704 |
| Sponza | Clustered | 4.078 | 6.095 | 6.150 | 0.371 | 13.335 | 13.696 | 13.860 | 15.313 |

The clustered GPU median was lower in every pair. The GPU interval fell by 54% for Bistro and 73% for Sponza. Display pacing affects the application intervals. For example, the median Bistro frame interval rose while its p95 fell. None of these 1,920 measured intervals exceeded 33 ms.

| GPU pass p50 | Bistro all | Bistro clustered | Sponza all | Sponza clustered |
| --- | ---: | ---: | ---: | ---: |
| Depth prepass | 0.649 | 0.748 | 0.469 | 0.649 |
| Depth pyramid | — | 0.018 | — | 0.019 |
| Light assignment | — | 0.051 | — | 0.050 |
| Diagnostic copy | — | 0.005 | — | 0.005 |
| Scene | 8.359 | 2.810 | 13.233 | 2.348 |

The prepass, reduction and assignment have real costs. Both comparison modes share the prepass so their scene timings isolate the effect of iterating shorter lists. Pass intervals include incoming barriers and can overlap other work. Independent medians do not add up to a frame time.

### Ordinary timing

For a second series, replace `--profile-graph --compare-lights` with `--benchmark`. Each mode ran three times, rotating which ran first. The camera, rig, shadow settings, validation and sample counts stayed the same. Here `single` measures the cost of shading every local light without the camera prepass. `all` adds depth reuse and `clustered` also reduces the light candidates.

| Scene | Mode | GPU p50 | GPU p95 | GPU p99 | CPU record p50 | Frame p50 | Frame p95 | Frame p99 | Worst frame | Over 33 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro | Single | 29.938 | 33.227 | 34.680 | 1.386 | 30.020 | 33.196 | 34.547 | 35.917 | 25 |
| Bistro | All | 10.465 | 11.171 | 11.837 | 1.486 | 10.848 | 19.272 | 20.012 | 21.020 | 0 |
| Bistro | Clustered | 4.626 | 4.922 | 4.987 | 1.516 | 13.332 | 13.726 | 13.886 | 14.118 | 0 |
| Sponza | Single | 28.683 | 31.120 | 32.435 | 0.400 | 28.721 | 31.026 | 32.397 | 33.789 | 1 |
| Sponza | All | 14.875 | 17.195 | 17.474 | 0.412 | 14.902 | 17.257 | 17.573 | 18.504 | 0 |
| Sponza | Clustered | 4.072 | 6.095 | 6.142 | 0.434 | 13.341 | 13.569 | 13.892 | 15.534 | 0 |

Both steps reduced GPU time in these dense scenes. The second geometry pass also raised median CPU recording time compared with the single pass. Small light sets may cost more to cluster than they save. The 32-light automatic threshold is a starting point for profiling on other hardware.

### Automatic selection

The smaller workloads repeated the ordinary comparison at 8, 32 and 64 lights with two pairs of launches per case. For example, run `.\build\win\render_bench.exe bistro --lights 32 --light-mode single --benchmark --no-validation` and repeat with `--light-mode clustered`. Reverse the order for the second pair. Each time below is the median of two per-launch medians in milliseconds.

| Scene | Lights | Single GPU | Clustered GPU | Single CPU record | Clustered CPU record | Pairs with lower clustered GPU time |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro | 8 | 3.091 | 2.580 | 1.186 | 1.506 | 1/2 |
| Bistro | 32 | 3.702 | 2.636 | 1.159 | 1.496 | 2/2 |
| Bistro | 64 | 4.333 | 2.661 | 1.182 | 1.491 | 2/2 |
| Sponza | 8 | 3.718 | 4.067 | 0.320 | 0.432 | 0/2 |
| Sponza | 32 | 4.443 | 4.065 | 0.334 | 0.427 | 2/2 |
| Sponza | 64 | 4.848 | 4.327 | 0.330 | 0.423 | 2/2 |

Clustering reduced the GPU median in all eight pairs at 32 and 64 lights, with higher CPU recording costs. At eight lights it won only one of four pairs. The single-pass Bistro median at eight lights changed from 2.112 to 4.069 ms between launches. This variation and the extra CPU cost favor retaining the single pass for small sets. The two modes remain selectable for different workloads.

### Occupancy, storage and image agreement

At 1280×720 the grid has 40×23 tiles and 24 depth slices, or 22,080 cells. An active cell survives the depth test. An occupied cell has at least one candidate. Mean is the number of candidates per active cell. Peak includes all candidates, even when a list falls back to evaluating every light.

| Scene and local lights | Active | Occupied | Mean | Peak | Overflow per frame | List bytes per slot |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro exterior, 8 | 13,729 | 12,577 | 1.05 | 3 | 0 | 264,960 |
| Bistro exterior, 1,024 | 13,729 | 13,412 | 79.95 | 219 | 0 | 5,740,800 |
| Sponza, 1,024 | 9,141 | 9,064 | 64.70 | 147 | 0 | 5,740,800 |
| Sponza, 512 moving | 9,141 | 9,059.22 | 32.58 | 82 | 0 | 2,914,560 |
| Bistro interior, 4 authored unbounded | 14,745 | 14,745 | 4.00 | 4 | 0 | 264,960 |
| Flight Helmet, 1,088 overlapping at 400×230 | 2,482 | 1,972 | 736.81 | 1,088 | 932 | 648,960 |

The additional cases each used one graph-profile launch. Sparse and interior cases forced clustering. The overlap case used Vulkan synchronization validation. At 1,024 lights each slot also allocated 65,536 bytes for the light table, 1,228,976 for the pyramid and 88,320 for the diagnostic copy. With two slots this cost 13.46 MiB more than all-lights evaluation, which already has the table. The camera prepass reused the scene depth allocation. Ordinary rendering saved the 88,320-byte copy per slot.

All eight dense HDR comparisons matched exactly, including 3,686,400 channels per comparison. Sparse, animated, unbounded and forced-overflow cases had zero maximum absolute error and zero RMS error too. The 932 overflowing cells used the full table, preserving even the final light. Also checked a one-slot Bistro run and a 901×549 Sponza view 4 under synchronization validation. The [GPU regression test](../tests/cluster_lights.cpp) uses lit and dark pixel controls and checks an eight-pose moving sequence, both sides of tile and depth boundaries, coplanar draws, transparency in front of and through cutouts, skinned geometry, sparse high indices, overflow and mixed custom surfaces. The [depth test](../tests/cluster_depth.cpp) checked 226,138 GPU samples across two slots at three window sizes with no error at or above 0.000001, including retries after rejected submissions.

### Comparison with previous rendering

All 15 default PNGs matched the Stage 2 files byte for byte under validation. These cover both Bistro scenes, six Sponza cameras and seven material views. Forcing clustering with the original lights preserved Bistro exterior and Sponza view 1 exactly. Bistro interior differed from the single pass by one green code value at two pixels out of 921,600. The same difference occurred with the prepass and all lights, with only one changed pixel when spatial AA was off. The clustered and all-lights paths agreed exactly before tone mapping. The remaining difference is between depth paths.

A separate source glTF and cooked version 4 comparison used 36 points and 12 spotlights around the repository's block mesh. Both files reported the same light counts and produced identical PNGs. Removing the local lights changed 412,177 pixels. The [cooked model test](../tests/cooked_model.cpp) also verifies a spotlight on a separate receiver with and without the cone. The [package test](../tests/asset_package.py) checks a project surface that discards pixels and selects one visible spot from 41 lights.

One Stage 3 globe check used `.\build\win\globe.exe --zoom-bench --profile-graph --no-validation --frames-in-flight 2` on the same machine. At 1280×800, seed 37, it reached 5.47 m with no stalled descent frames. The 510 measured intervals had a median of 13.33 ms, p95 of 14.20 ms, p99 of 15.06 ms and worst of 15.56 ms. The logged schedules skipped the camera prepass and light assignment. This single run did not reproduce the earlier [slot waits and streaming spikes](#pass-timing-and-image-storage). Those intermittent issues remain open.

The [editor guide](EDITOR.md#local-lights) covers authoring lights. Captures and logs are local under `build/benchmarks/clustered/`. Use `final-*` for the four paired graph profiles, `ordinary-*` for the three-mode timing series, `curve-*` for light counts around the threshold, `checked-*` for the default image comparisons, and `delta-*` for the interior depth comparison. These numbers describe one Windows GPU. Other GPUs and platforms need independent timing and image checks.

## Render graph measurements

Stage 2 runs the [render graph](../engine/renderer/README.md#render-graph) on the same scenes. To inspect one frame configuration and run the regression tests, use these commands from the repository root.

```powershell
.\build\win\render_bench.exe bistro --profile-graph --no-validation
.\build\win\render_bench.exe helmet --profile-graph --no-aa --no-shadows
.\build\win\globe.exe --zoom-bench --profile-graph --no-validation --frames-in-flight 2
$env:VK_LAYER_VALIDATE_SYNC = "1"
ctest --test-dir build\win --output-on-failure -R "^(render_graph|graph_storage|graph_history|scene_ids|frame_slots|frame_recovery)_test$"
```

### Frame pacing

These runs used the Windows Release working tree based on `641bfb8` with MSVC 19.44.35222, GeForce RTX 4070 SUPER and NVIDIA 596.49. Each workload used four pairs of launches with validation disabled, alternating which slot count went first. Bistro exterior and Sponza used view 1, 1280×720, default lighting, shadows and spatial AA, with `--benchmark`. Globe used `--zoom-bench --gpu-timing` at 1280×800 with seed 37. Each launch skipped 30 warmup frames and measured 120 fixed-view or 510 zoom frames. Times are milliseconds. Each percentile is the median of four per-launch nearest-rank percentiles. Worst and over-33 counts cover all samples per row. The last column is the median peak of all renderer allocations, including upload staging.

| Scene | Slots | Frame p50 | p95 | p99 | Worst | Over 33 ms | GPU p50 | CPU record p50 | Peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Bistro | 1 | 13.33 | 13.84 | 14.45 | 15.97 | 0 | 2.72 | 1.21 | 2,372.5 |
| Bistro | 2 | 13.34 | 13.91 | 14.33 | 15.33 | 0 | 2.33 | 1.35 | 2,403.5 |
| Sponza | 1 | 13.33 | 13.86 | 14.35 | 15.88 | 0 | 3.56 | 0.35 | 8,863.7 |
| Sponza | 2 | 13.33 | 13.83 | 14.63 | 16.32 | 0 | 3.53 | 0.34 | 8,894.7 |
| Globe | 1 | 13.33 | 14.00 | 14.58 | 15.99 | 0 | 4.63 | 0.13 | 405.5 |
| Globe | 2 | 13.33 | 14.04 | 14.53 | 36.50 | 2 | 4.64 | 0.13 | 477.0 |

Frame intervals were close to [Stage 1](#frame-scheduling-comparison) at the median. Every zoom run reached 5.47 m with zero stalled descent frames. Both over-33 ms frames were in one two-slot run. Its p50 was 7.79 ms and its p95 was 24.90 ms. On its slowest frame the CPU spent 35.11 ms waiting for a reused slot, 0.016 ms streaming and 0.15 ms recording. The prior submission in that slot measured 36.82 ms on the GPU timeline. The new submission measured 3.36 ms. GPU intervals can include waits. The cause of that outlier remains open.

### Pass timing and image storage

`--profile-graph` adds completion markers, so the following results use separate launches. The per-pass numbers include incoming barriers and any device-side delays between markers. The presentation step only transitions the image and exposes readback data when needed. The CPU presentation call has its own timer.

One detailed launch per scene and slot count gave the following median intervals in milliseconds at the same resolution and camera with validation disabled. Each pair is GPU interval / CPU command recording. The presentation transition rounded to 0.000 ms on the GPU. Per-pass medians cannot be added to obtain a frame median.

| Scene | Slots | Shadows | Scene color | Resolve | Spatial AA |
| --- | ---: | ---: | ---: | ---: | ---: |
| Bistro | 1 | 1.330 / 0.793 | 0.802 / 0.268 | 0.011 / 0.004 | 0.028 / 0.002 |
| Bistro | 2 | 1.329 / 0.802 | 0.801 / 0.274 | 0.011 / 0.004 | 0.028 / 0.003 |
| Sponza | 1 | 1.948 / 0.211 | 1.369 / 0.087 | 0.016 / 0.004 | 0.053 / 0.003 |
| Sponza | 2 | 1.944 / 0.211 | 1.320 / 0.084 | 0.016 / 0.004 | 0.050 / 0.003 |

Six additional zoom launches used `--profile-graph`. In `globe-split-1-2.log`, the CPU waited 34.91 ms for submission 993 during a 36.49 ms frame. That submission and the current submission 995 both measured about 3.4 ms of GPU time and had no upload. In the same run, submission 688 spent 0.17 ms in the upload batch and 23.49 ms between upload completion and the first graphics boundary. These are separate events. The application markers do not identify the source of the delay outside the measured GPU intervals.

A final check after sizing timestamp pools per frame slot caught a different hitch in `globe-review-1-2.log`. Frame 352 took 37.645 ms at 348 m. The CPU spent 35.99 ms in the streaming interval around [`Landscape::follow`](../engine/planet/view/landscape.cpp) and 0.011 ms waiting for the slot. The GPU measured 1.70 ms for this frame. The streaming timer includes mesh preparation and scheduling, so it cannot identify a specific operation. The paired one-slot launch peaked at 15.12 ms. These isolated events do not establish a consistent difference between slot counts.

For cold launches of Flight Helmet under synchronization validation at 1280×720 with two slots, the profiler reported the following device allocation sizes. The counts include the presentation transition and exclude uploads. These runs used no history. The reported memory covers graph attachments across both slots. It excludes the swapchain, imported assets, streams and staging.

| Shadows | Spatial AA | Passes | Transients per slot | Attachment MiB |
| --- | --- | ---: | ---: | ---: |
| On | On | 5 | 4 | 62 |
| On | Off | 4 | 3 | 54.5 |
| Off | On | 4 | 3 | 30 |
| Off | Off | 3 | 2 | 22.5 |

The unused shadow pass disappears with its atlas. Turning AA off lets resolve write directly to the swapchain. Toggling either feature off after use leaves the pool warm until an extent or format change or asset release.

The default scene's attachment lifetimes overlap or require different formats. The [GPU storage test](../tests/graph_storage.cpp) constructs a case with genuine reuse. Three 64×64 RGBA16F images need two physical allocations, reducing the logical texel footprint from 96 to 64 KiB before device padding. The test reads back red and blue from the same storage on opposite sides of the lifetime boundary, with green alive across both. It rotates readback buffers and checks all nine samples.

### Image and identity checks

Under Vulkan synchronization validation, Bistro exterior, Bistro interior and Sponza view 1 matched their pre-graph PNGs byte for byte with one and two slots. The other five Sponza cameras and seven material views also matched with two slots. A [custom resolve](../tests/shaders/history.frag) compared the prior submitted pose against independent current-frame references through uncaptured frames, slot reuse and rejected submissions. The [identity shader](../tests/shaders/identities.frag) verified stable output after input permutations and changed pixels when individual IDs changed.

The [8,192-player replay](#animated-visibility-check) used the same options as Stage 1. Both slot counts matched the Stage 1 capture at 2.5 s. All 180 measured visible and detailed counts matched the CPU reference, draw counts matched across modes and neither loop made new device allocations. The one- and two-slot renderers held 31,433,952 and 55,225,312 bytes respectively.

Local artifacts under `build/benchmarks/graph/` include `*-whole-*` for ordinary fixed views, `globe-zoom-*` and `globe-repeat-*` for the eight ordinary zoom runs, `*-split-*` for detailed timing, `*-review-*` for the final profiler and image checks, `*-validated-*` and `control-*` for image checks, and `crowd-*` for the replay. Existing assets and reference PNGs remain in their original directories.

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
- **Bistro interior** exercises high draw counts, overlapping props, emissive surfaces and the four FBX point lights. The runner scales their intensities by 1/2,200 and adds a weak analytic environment at 0.22. Use `--local-shadows soft --source-radius 0.08` to include shadows from the point lights.

The engine prefilters a Radiance panorama into an atlas with 256×128 texels per band, with six reflection roughness levels and one diffuse level. It caps bright samples at 16 in linear space during filtering to limit duplicate sunlight. The physical cameras retain their position, yaw, pitch and vertical field of view. The runner raises the Bistro near plane from 1 mm to 5 cm for depth precision. It uses the static FBX pose.

The renderer currently lacks local reflections, glass transmission and refraction. Blended primitives sort by bounds center. Overlapping triangles inside a single draw can still disagree with ideal transparency order. The exterior and the interior use the regular FBX releases. The extra wine scene and its nested liquid materials remain available in the original ORCA files.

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
.\build\win\globe.exe --zoom-bench --profile-graph --no-validation
```

This separate 1280×800 test runs a 540-frame zoom in and out with seed 37 by default. Use `--seed N` for other worlds. The camera advances in real time, so the exact frame at a particular altitude can vary. The default benchmark collects CPU timing without adding GPU queries. `--gpu-timing` adds a timestamp pair. `--profile-graph` adds a breakdown of the slowest frame, the prior use of its slot and the longest GPU interval when distinct. The report includes the upload payload, GPU upload timing when present, the gap to the first pass and the peak size of graph attachments. The validation switch also works for interactive flight.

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
