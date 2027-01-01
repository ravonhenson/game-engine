# Renderer roadmap

This is the plan for the shared renderer. Each stage has an observable result and a way to check it. Use the [benchmark scenes](RENDER_BENCHMARKS.md), the globe's streaming route and the animated battlefield as different workloads. Keep one working comparison path while introducing each change.

**Status** — The original six stages, all seven [DDGI steps](#ddgi-build-order) and [local light shadows](#2-local-light-shadows) are implemented. Review the [local shadow measurements](RENDER_BENCHMARKS.md#local-light-shadow-measurements) before [scene reflections](#3-scene-reflections). Area lights remain fourth.

- Stage 1 has [scheduling measurements](RENDER_BENCHMARKS.md#frame-scheduling-comparison), [frame lifecycle notes](../engine/renderer/README.md#frame-lifecycle), an [animation comparison](../tests/frame_slots.cpp) and [recovery tests](../tests/frame_recovery.mm).
- Stage 2 has [graph measurements](RENDER_BENCHMARKS.md#render-graph-measurements), [resource and history rules](../engine/renderer/README.md#render-graph) and [scene ID conventions](../engine/renderer/README.md#scene-identities).
- Stage 3 has [clustered lighting measurements](RENDER_BENCHMARKS.md#clustered-forward-measurements), [shader and depth rules](../engine/renderer/README.md#clustered-forward-rendering) and [linear image checks](../tests/cluster_lights.cpp).
- Stage 4 includes [motion and history rules](../engine/renderer/README.md#temporal-anti-aliasing), [reprojection tests](../tests/temporal_rendering.cpp), [coverage tests](../tests/temporal_quality.cpp) and [moving comparisons](RENDER_BENCHMARKS.md#temporal-rendering-measurements).
- Stage 5 has [geometry measurements](RENDER_BENCHMARKS.md#gpu-driven-geometry-measurements), [selection and history rules](../engine/renderer/README.md#gpu-driven-geometry), [visibility and recovery tests](../tests/geometry_rendering.cpp) and [HDR comparisons](../tools/bench_geometry.h).
- Stage 6 has a [reference path tracer](../engine/renderer/README.md#reference-path-tracer), [transport checks](../tests/path_transport.cpp), [geometry checks](../tests/path_geometry.cpp) and [convergence and lighting measurements](RENDER_BENCHMARKS.md#reference-path-tracing-measurements).
- DDGI step 1 has a [CPU-filled probe volume and common lookup](../engine/renderer/README.md#diffuse-probe-lighting), [pixel parity tests](../tests/probe_rendering.cpp) and [isolated lighting measurements](RENDER_BENCHMARKS.md#diffuse-probe-measurements).
- DDGI step 2 has [GPU acceleration structures and probe rays](../engine/renderer/README.md#gpu-probe-rays), [CPU replay](../tests/probe_ray_reference.cpp), [GPU checks](../tests/probe_ray_rendering.cpp) and [six-scene traversal measurements](RENDER_BENCHMARKS.md#probe-ray-measurements).
- DDGI step 3 has [GPU hit lighting and temporal blending](../engine/renderer/README.md#live-probe-lighting), [CPU replay](../tests/probe_update_reference.cpp), [Vulkan checks](../tests/probe_update_rendering.cpp) and [live lighting measurements](RENDER_BENCHMARKS.md#live-probe-measurements).
- DDGI step 4 has [last-frame diffuse feedback](../engine/renderer/README.md#last-frame-probe-feedback), [closed-box and rotation tests](../tests/probe_update_rendering.cpp) and [paired convergence measurements](RENDER_BENCHMARKS.md#probe-feedback-measurements).
- DDGI step 5 has [probe classification and relocation](../engine/renderer/README.md#probe-states), [thin-wall and history tests](../tests/probe_update_rendering.cpp) and [paired measurements](RENDER_BENCHMARKS.md#probe-state-measurements).
- DDGI step 6 has [adaptive history](../engine/renderer/README.md#fast-changes), [scene change tracking](../engine/renderer/vulkan/probe_changes.cpp) and [motion measurements](RENDER_BENCHMARKS.md#probe-motion-measurements) for lights, material edits and streamed geometry.
- DDGI step 7 has [nested scrolling grids](../engine/renderer/README.md#nested-grids), [world-space remapping tests](../tests/probe_volume_test.cpp) and a [camera study](RENDER_BENCHMARKS.md#scrolling-and-zoom) with pan, zoom and cuts.

## 1. Frame scheduling and synchronization

Let the CPU prepare a second frame while the GPU consumes the first. Retain a single-frame option for debugging and comparison.

- Give each frame slot its own command storage, acquisition semaphore, mutable camera and lighting data, descriptors, instance streams, pose buffers, render targets and profiling storage. Share immutable assets and pipelines. Keep the presentation wait semaphore with its swapchain image.
- Identify successful submissions by monotonically increasing values. Reuse a slot or free a replaced resource only once its last submission has completed. Handle a skipped frame, rejected submission, window resize, asset reset and synchronous capture without advancing the wrong slot.
- Record uploads separately from graphics. Batch copies, track completion, wait at the first consuming work and preserve pending CPU payloads if submission fails. A separate physical transfer queue is optional.
- Attribute CPU and GPU timings to the correct submission. Measure frame intervals, queue waits, input sampling through presentation submission and the cost in memory. Distinguish application latency from physical display latency.

**Review** — Compare one and two frames in flight under validation and with validation disabled. Match fixed-view PNGs, verify moving cameras and animated poses, change meshes while both slots are busy, and check failure recovery. Report p50, p95, p99 and long frames during streaming. Two slots alone do not guarantee elimination of a hitch.

## 2. Render graph and resource management

Describe pass reads and writes, compile their order, generate barriers, and track lifetime and memory use. Start with transient attachments, persistent resources and explicit previous-frame history. A reused slot may contain frame N−2 while the required history is N−1. Keep history valid across normal slot reuse, and invalidate it on discontinuities.

Define stable object, geometry, material and light identities here. They must survive reordering of a visible draw list. Add resource inspection, pass timing and safe transient reuse.

**Review** — Run today's passes through the graph with matching output. Check unused-pass elimination, dependency errors, resizing, history validity and peak memory. An animated test must read the last successfully rendered frame.

**Implementation** — The [compiler](../engine/renderer/render_graph.cpp) validates dependencies, prunes unused work, assigns transient images and generates transitions. The [Vulkan implementation](../engine/renderer/vulkan/frame_graph.cpp) caches the plans, prepares per-slot bindings and tracks history by successful queue submission. Custom resolves can request prior HDR input independently of [temporal filtering](#4-temporal-rendering-and-anti-aliasing).

The [compiler test](../tests/render_graph.cpp) checks ordering and errors. The [storage test](../tests/graph_storage.cpp) reads back three logical images sharing two Vulkan allocations. The [history test](../tests/graph_history.cpp) compares animated pixels with the preceding pose and exercises invalidation, skipped frames and rejected submissions. The [ID test](../tests/scene_ids.cpp) shuffles draws, instances, models and lights across five submission paths.

## 3. Clustered forward rendering

Add a depth prepass with matching cutout coverage. Use that depth for a hierarchical depth pyramid and future ambient occlusion. Build camera-space clusters, assign finite-range point and spot lights on the GPU and expose the light list to built-in and custom surfaces. Preserve lighting for transparent fragments, including those in front of or beyond the first opaque hit. Support unbounded lights and handle list overflow explicitly.

Remove the project editor's single-point-light restriction and the fixed per-frame light array limit. Keep an all-lights shader as a reference.

**Review** — Compare linear HDR results before tone mapping with a stated numerical tolerance. Test sparse, dense and overlapping light distributions, animated lights, transparency and cluster boundaries. Measure assignment cost, lighting cost, occupancy, overflow and memory separately.

**Implementation** — The [camera depth pass](../engine/renderer/vulkan/passes.cpp) shares geometry placement and mask coverage with the color pass. A [maximum-depth pyramid](../engine/renderer/shaders/pyramid.comp) limits [GPU light assignment](../engine/renderer/shaders/clusters.comp) to potentially visible slices. The [surface helpers](../engine/renderer/shaders/lights.glsl) preserve light order and fall back to the full list on overflow. The editor, player and asset pipeline support multiple point lights and spotlights. Sun shadows stay directional. Stage 5 shares the depth pyramid with object culling. Ambient occlusion can reuse it later.

The [pyramid test](../tests/cluster_depth.cpp) checks every level against an analytic scene. The [lighting test](../tests/cluster_lights.cpp) compares linear RGBA with an absolute tolerance of 0.001 per channel, including moving lights, skinning, cutout and blended surfaces, custom shaders and overflow. The [export test](../tests/asset_package.py) checks a relocated game against an independent reference shader.

## 4. Temporal rendering and anti-aliasing

Generate motion vectors from current and previous camera transforms, object transforms and skinning poses. Preserve the prior pose of each animated soldier through instance reordering. Handle procedural motion, camera cuts, teleports, new objects, disocclusion, LOD changes, resizing and dynamic resolution. Add jitter, history reprojection, rejection and a spatial fallback.

**Review** — Compare repeatable moving views and animation sequences for shimmer, ghosting and edge stability. Include a static camera, moving actors, fast turns and an abrupt cut. Inspect motion and rejection buffers.

**Implementation** — [Motion history](../engine/renderer/vulkan/temporal.cpp) matches previous transforms and skinning poses by stable ID after queue acceptance. Standard surfaces share depth and motion work. The [temporal filter](../engine/renderer/shaders/temporal.frag) verifies each history tap against surface identity and depth, clips color and uses the spatial filter on rejection. An independent output-resolution history survives changes of internal render scale. The overlay and debug views stay outside feedback.

## 5. GPU-driven geometry

The renderer shares mesh buffer pages, geometry and material tables. Compute shaders select LOD, test visibility and generate counted indirect lists for ordinary meshes and animated instances. Each shadow tile tests its own casters, including objects outside the camera view. Compatible dense workloads use GPU lists automatically. Current-frame depth rejection and previous-depth prediction are opt-in. Prediction retests all candidates against current depth before color.

**Review** — Compare visibility and shadows with an unculled reference while moving through dense scenes. Measure CPU submission, GPU culling, emitted draws and triangles for both camera and shadow passes. Watch for disappearing geometry when occluders move.

## 6. Reference path tracer

Render a static scene progressively on the CPU. Share the imported geometry, transforms, materials, lighting, camera and exposure with Vulkan. Traverse two levels of bounding volumes and combine light and material sampling with multiple importance sampling. Accumulate direct light, sky and indirect bounces separately in linear HDR. Record unsupported behavior and restart accumulation when inputs change.

**Review** — Verify convergence on controlled lighting scenes, save repeatable high-sample references and compare real-time bounce lighting against them. Keep any later interactive denoising separate from the reference.

## Real-time lighting roadmap

The four priorities below follow the original six renderer stages. The order and DDGI build sequence are settled. Keep the current Vulkan path as a baseline and compare each addition against the [Stage 6 HDR captures](RENDER_BENCHMARKS.md#reference-path-tracing-measurements) with the same scene, camera, exposure and sampling grid.

### 1. Global illumination

Use **dynamic diffuse global illumination (DDGI)**. Hardware ray tracing is optional. Require it only for live advanced lighting. The ordinary clustered renderer must start and play without ray tracing features, extensions or a probe volume. Keep the CPU path tracer as a validation tool. It can supply a fixed volume without a GPU ray tracing device.

#### DDGI build order

1. **Probe volume and lookup (implemented).** Fill every probe from the CPU path tracer. Interpolate the eight cell corners in world space, using directional distance and squared distance to reject blocked samples. Feed the same diffuse estimate to realistic, toon and zine shading. Replace diffuse sky within coverage, preserve the existing fallback outside, and compare the first visible surface against the independent path-traced camera image.
2. **GPU acceleration structures and rays (implemented).** Share a bottom-level structure per mesh revision or distinct skinned pose and maintain a top-level structure over objects in each frame slot. Trace 64 rays per active probe. Check hit distances, normals, material IDs, masks, transforms and sky misses against CPU rays before adding shading.
3. **Hit lighting and blending (implemented).** Shade the hits using materials, sun, local lights with visibility, emission and the sky on misses. Accumulate directional light, distance and squared distance. Use 0.97 previous weight and 0.03 new weight for valid history. Initialize new data from observations.
4. **Last-frame feedback (implemented).** Reflect indirect light from the last accepted probe update at ray hits. Keep read and write volumes distinct and publish only successful updates. Check energy stability and convergence against multi-bounce CPU transport.
5. **Probe states (implemented).** Classify probes, relocate unsafe centers or disable them, and reset affected history. Track valid, relocated and inactive counts and test thin walls.
6. **Fast changes (implemented).** Respond to moving lights, edits and streaming without leaving stale illumination. Measure settling, flicker, update time, memory and frame-time spikes.
7. **Nested grids (implemented).** Add scrolling grids with fine spacing near the viewer and coarse spacing farther out. Preserve overlapping cells, initialize exposed cells and blend across boundaries. Test camera cuts, zoom and large worlds.

The live path surveys the grid against the two-level hierarchy, traces 64 rays per active probe and lights their first hits. Diffuse hits can sample the last accepted volume. Motion shortens history according to its scale. Tiny changes keep the 0.97 history weight and abrupt edits can discard stale light immediately. Clustered forward shading reads the new volume in the same frame. For the step 5 control use a fixed grid with `ProbeUpdate::adaptive` disabled. Also disable `classify` for step 4 and `feedback` for step 3. The CPU fill bypasses this update loop so lookup and shading can be measured independently.

**Review** — Measure direct light, diffuse sky, diffuse bounce, direct diffuse illumination from emitters and reflected specular separately. Turning off the environment leaves point-light bounces intact. The original tracer's indirect layer also includes glossy transport. Use matched linear HDR contributions to check red and green wall transfer in the point room, the ceiling panel in the area room, and exposed versus sheltered surfaces in Bistro and Sponza.

The [DDGI review](RENDER_BENCHMARKS.md#ddgi-motion-and-visibility-review) covers uninterrupted sun and lamp motion, moving soldiers, occluded sky reflections, the path-traced near-blocker control and grid focus. Live lighting is an [application option](../engine/renderer/README.md#live-probes-in-applications). Ray scratch is shared between frame slots. Classification still surveys inactive cells so they can become active again.

### 2. Local light shadows

**Implemented** — [Local shadows](../engine/renderer/README.md#local-light-shadows) give point lights and spotlights direct visibility in clustered and full-list shading. A persistent atlas reuses valid tiles and budgets complete lights. Light-space culling includes offscreen and animated casters. The [ray reference](../engine/renderer/path/integrator.cpp) samples spherical sources when `source_radius` is positive. `radius` still controls attenuation. Rectangular emitters belong to priority 4.

**Review** — [Compare the point room and Bistro interior](RENDER_BENCHMARKS.md#local-light-shadow-measurements) on shared opaque pixels. The [GPU regression test](../tests/local_shadows.cpp) moves a spotlight and a blocker independently, changes skin poses and cutouts, crosses cube faces, reorders lights and exceeds the update and storage budgets. A visibility scanline compares hard edges, source size, falloff and contact hardening to the tracer.

**Stability checks** — The [continuous benchmark replay](RENDER_BENCHMARKS.md#benchmark-flicker-regression) covers all 16 cameras across nine presets. Run `ctest --test-dir build/win -L stability --output-on-failure` with the assets installed. For renderer changes, compare both routes with a saved build and a 64-sample reference at every pose. Check the largest changes and the first step after stopping. The [generated chart](../tests/temporal_quality.cpp) and [reprojection tests](../tests/temporal_rendering.cpp) cover edge contrast, distant slats, clipping, glass and trails on an exposed wall without external assets.

### 3. Scene reflections

Reflect surrounding geometry on glossy and metallic surfaces. Vary sharpness with roughness and handle geometry that moves off screen. Blend with the environment fallback without counting the same specular energy twice.

**Review** — Use the room's metal sphere and FlightHelmet. Compare specular HDR against the tracer while rotating the camera. Check the screen edges, newly visible surfaces and the response to a moving object.

### 4. Area lights

Start with a rectangular emitter matching the ceiling panel in the area-light room. Connect its visible emission, direct diffuse and specular lighting, soft shadows and contribution to GI. Count the panel's energy once.

**Review** — Measure the panel and the receiving surfaces separately. The visible panel alone accounts for all Vulkan lighting in the original room capture. Compare light falloff, reflected shape, penumbra width and bounce while varying panel size and distance.

## Measurement record

For every stage, retain a reproducible command, scene and camera, source and build settings, hardware, validation mode, warmup and sample counts, frame timings, image comparisons and known gaps. The [renderer implementation guide](../engine/renderer/README.md) describes current behavior.
