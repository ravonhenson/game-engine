# Renderer

See the [renderer roadmap](../../docs/RENDERER_ROADMAP.md) for the six implemented stages and the [real-time lighting plan](../../docs/RENDERER_ROADMAP.md#real-time-lighting-roadmap).

The [renderer](include/engine/engine.h) provides PBR, a shadow pass and a fullscreen tone mapper. An application can replace the fragment shader for surfaces, the fullscreen pass, or both. The engine still owns vertex inputs, depth testing, textures, the HDR target and presentation.

Generated geometry, imported meshes and material mip chains share the current slot's staging allocation. Each transfer batch has its own command buffer. The renderer retains pending CPU payloads through a rejected submission. `app.stats().uploads` reports cumulative accepted batches and bytes. See the [asset guide](../../docs/ASSETS.md) for the cooked formats, texture budgets and comparison viewer.

The optional `environment` argument to `Engine::open` loads a Radiance HDR panorama into the environment atlas. [Clustered forward rendering](#clustered-forward-rendering) assigns point lights and spotlights to regions of the camera frustum. Use [the benchmark scenes](../../docs/RENDER_BENCHMARKS.md) to inspect these paths.

`Lighting::antialiasing` defaults to true with [spatial filtering](shaders/spatial.glsl). Set `Lighting::temporal_aa` to true for [motion-compensated temporal AA](#temporal-anti-aliasing). Set `antialiasing` to false for unfiltered native output at full resolution.

The last argument of `Engine::open` is a `RendererOptions` value. Two frames in flight are enabled by default. Set `{.frames_in_flight = 1}` for serial slot reuse. The engine rejects other counts. The default requests Vulkan API validation even for Release builds. For timing a specific renderer instance, pass `{.validation = false}` to omit the layer and debug messenger. This leaves asset and draw input checks in place. Applications and tests keep their defaults.

## Frame lifecycle

Applications can prepare [scene data](../scene/include/engine/scene.h) without linking Vulkan or opening a window. [Engine](engine.cpp) validates draw inputs and owns the window. The [frame loop](vulkan/vk_renderer.cpp) coordinates the following parts.

| Module | Responsibility |
| --- | --- |
| [Context](vulkan/context.cpp) | Instance, surface, device, graphics queue, command pool and completion timeline |
| [Swapchain](vulkan/swapchain.cpp) | Images, views, binary semaphores, acquire, submit and present |
| [FrameSlot](vulkan/state.h) | Upload and graphics command buffers, last submission ID, mutable scene data and descriptors |
| [Graph compiler](render_graph.cpp) | Dependency validation, pass order, lifetime analysis, transient reuse and barriers |
| [FrameGraph](vulkan/frame_graph.cpp) | Cached Vulkan plans, attachment pools, persistent bindings and submitted history |
| [Resources](vulkan/resources.cpp) | Device allocations, staged copies, shared mesh and texture storage and deferred mesh destruction |
| [Pipelines](vulkan/pipelines.cpp) | Shader programs and graphics pipelines for the target format |
| [ClusterFrame](vulkan/clusters.cpp) | Per-slot light table, depth reduction, assignment and diagnostic readback |
| [GeometryFrame](vulkan/geometry.cpp) | Per-slot geometry, material and indirect buffers for the camera and shadow atlas |
| [MotionHistory](vulkan/temporal.cpp) | Previous camera, transform and pose snapshots matched by stable IDs |
| [Passes](vulkan/passes.cpp) | Record culling, shadows, camera depth, lighting, scene, resolve and readback commands |
| [FrameProfiler](vulkan/profiler.cpp) | Timestamp queries and delayed counts for submitted frames |

The renderer requests Vulkan 1.3 with timeline semaphores, synchronization2 and dynamic rendering. One graphics queue handles uploads, compute, drawing and presentation.

1. For temporal rendering, prepare the CPU motion records while the GPU can still use the preceding slot. Select the next slot by the number of successful submissions modulo `frames_in_flight`. Wait for that slot's previous timeline value. A never-used slot has no wait. Release completed temporary staging and spend up to roughly 1 ms freeing eligible old meshes.
2. Acquire a swapchain image using the slot's binary semaphore. Read its prior query range and visibility counts before replacing the slot's camera, lights, instance transforms, pose palette, indices, bounds and indirect arguments. Prepare the compiled frame graph, select images from the slot pool or history pair and refresh changed descriptor bindings. Both slots use the same immutable pipelines, textures and mesh storage.
3. If copies are pending, record them into a separate primary command buffer. Its copy-to-vertex-input and copy-to-fragment-shader barriers cover subsequent commands on this queue. Submit the optional copy batch and the graphics batch together through `vkQueueSubmit2`. Only the graphics batch waits for the acquired image. This design uses one physical queue and one acceptance point for both batches.
4. Signal the completion timeline with a new one-based ID and signal a presentation semaphore belonging to the **image**. Presentation may continue using that semaphore after the frame slot is reusable. Commit history and pending upload counters and release CPU payloads only on success. Mesh replacement and release retain the old allocation through the last submission that could reference it.
5. Present. A PNG, linear HDR or temporal capture waits for its own submission before reading pixels. Resize and interrupted acquisition rebuild swapchain-dependent state at an idle boundary. Explicit asset reset, surface pipeline replacement and shutdown can also block. Ordinary streaming needs no queue idle.

A minimized window skips submission. If a draw fails after acquisition, the next attempt replaces the acquired image and its binary synchronization objects. An unsuccessful queue submission reserves no timeline value. A submission accepted before a presentation or file error still counts. After device or surface loss, destroy the engine and open a new one.

### Profiling and frame identity

Enable profiling before drawing. `stats().submitted` identifies the latest successful submission, and the CPU scopes describe the current render call. `frame.completed_submission` is the one-based ID for the delayed `previous_gpu_ms`, `previous_instances`, `previous_shadows`, `previous_clusters`, `previous_passes` and upload results. A zero ID means no results were collected. With two slots the third ordinary render returns results for submission 1. Rejected submissions and explicit draining can interrupt that pattern, so match by ID. `app.drain_profiles(results)` waits for remaining results in order without a new render or presentation. Subsequent calls return only newly pending results.

`fence_ms` retains its original API name and now times the timeline wait for slot reuse. `outstanding_at_prepare` samples the number of earlier submissions still incomplete after acquisition. A positive reading shows CPU preparation began with an outstanding submission. The GPU may itself be waiting. `upload_record_ms` includes staging allocation, host copies and transfer recording. `record_ms` measures graph preparation, camera update and graphics recording. `poll_to_present_ms` spans the most recent event poll through return from the presentation call when a poll was supplied. Physical display latency is outside this measurement. GPU timestamps span the start of the optional upload or graphics commands through the end of graphics. Overlapping submissions and waits can affect this interval.

## Render graph

The [compiler](render_graph.cpp) takes [named resources and pass declarations](include/engine/render_graph.h) without Vulkan or a window. Each handle describes one resource version. Declare a writer once, list reads with the access they require and mark externally observable passes as sinks. Use an explicit `after` dependency for ordering that has no data edge. A read needs a producer or an initialized import. Compilation rejects invalid references, incompatible accesses, duplicate writers, conflicting uses, uninitialized reads, use after presentation and cycles. It checks unused branches too.

The compiler orders dependencies before consumers and drops unreachable passes. A resource lives from its first use through its last use, inclusive. Two transient images can use one allocation only when their format and dimensions match and their lifetimes are disjoint. Transitions follow the backing image through each change of owner. The [Vulkan backend](vulkan/frame_graph.cpp) caches the schedule and synchronization2 barriers per configuration. At recording time it fills in the actual buffer and image handles.

The render graph can run visibility and indirect draw generation, instance culling, the shadow atlas, camera depth, depth reduction, light assignment, the scene, linear capture, motion, transparency confidence, resolve, spatial or temporal AA and PNG capture. The final step transitions the output for presentation and makes readbacks visible to the host. The overlay stays inside the last color pass. The host calls presentation after submission. Asset transfers are a separate batch with their own transfer dependencies. Mesh and texture storage stays in the asset cache.

- **Transient images** come from a pool per frame slot. Slot reuse waits for the previous timeline value. A cold run with shadows off drops the unused atlas producer. Disabling AA at native resolution directs resolve to the swapchain. Turning features off after use keeps allocations warm at that size. An internal size change trims obsolete attachments in the slot that has passed its timeline wait. Compatible fixed-size targets, including an active shadow atlas, stay allocated. Resize, format change or `release_assets()` releases the pools.
- **Persistent inputs** include the environment atlas, camera, light table and instance streams. The graph tracks GPU writes to the depth pyramid, cluster lists, instance indices and indirect commands used by later stages.
- **External resources** include the acquired window image and optional capture buffers. Their owners handle creation and retirement.
- **History** follows accepted submissions across slots. To enable it, set `EffectProgram::history` on a program with a custom resolve. The scene writes directly into alternating HDR images. The [resolve interface](shaders/resolve.glsl) exposes `previousHdr` at set 0 binding 6. Read it only when `historyValid()` returns true. It contains the last submitted **scene** output, before resolve, AA or UI. The same rule applies to a packed effect's intermediate. A history-enabled run allocates one image on its first submission and a second on its next. Disabled programs use the ordinary transient HDR target.

A skipped or rejected submission leaves the prior history intact. A same-size, same-format swapchain rebuild also preserves it. A new extent or format, a different submitted frame effect, a gap in history use, successful surface reload or asset reset invalidates it. Call `app.reset_history()` on a camera cut. Invalidation by itself leaves the images allocated for reuse. An internal resolution change invalidates the raw effect history and retains old allocations through their last reader. Temporal filtering has its own output-resolution history.

### Inspect a frame

`app.inspect_graph()` copies the latest accepted plan on demand. The snapshot records the submission ID, frame slot, input history submission (zero when invalid), executed steps, removed passes, uses, barriers, resource lifetimes and physical slot mapping. `graph::unused` marks an absent lifetime or physical slot. Resize to a different extent or format and asset release clear the snapshot.

`allocation_bytes` lists actual allocation sizes in logical resource order. Aliases refer to the same storage. Use `active_transient_bytes` for the unique active allocations in this slot, `pooled_bytes` for all retained slot images, `history_bytes` for all retained history images and `peak_bytes` for the combined high-water mark across accepted frames. The plan's `transient_bytes` and `unaliased_bytes` estimate texel storage before device padding. Swapchain allocations belong to the window system. `stats().device_memory` covers all explicit renderer allocations, including assets, buffers and staging.

Enable `profile::Detail::graph` before rendering for per-pass `record_ms` and optional `gpu_ms` values in `frame.previous_passes`. Match them by `completed_submission` and drain the tail. Each slot grows its own query pool as larger schedules arrive, after collecting the prior results. GPU intervals include the incoming barriers and any device-side waits between completion markers. When an upload batch runs, `previous_upload_bytes` and `previous_upload_gpu_ms` report its payload and GPU interval. `previous_before_graph_ms` spans the end of that batch (or frame start) to the first graphics pass boundary. Both readings can include queue waits. The Present interval covers transitions, while `present_ms` times the host call. Use [the benchmark command](../../docs/RENDER_BENCHMARKS.md#render-graph-measurements) for a pass and memory report.

## Scene identities

`ObjectId`, `GeometryId`, `MaterialId` and `LightId` are distinct 32-bit keys in [scene.h](../scene/include/engine/scene.h). Zero means anonymous. Keep IDs stable when sorting, culling or moving an object. A game can supply its own unique nonzero keys below `0x80000000` or allocate an ID once with `ObjectId::create()` and its equivalents. Generated IDs use the high half and are local to this process.

- `load_model()` gives each placed primitive and light a fresh identity. Repeated loads share the cached primitive's geometry and material IDs. Copying a draw or material preserves its identity. Assign a fresh ID to represent a distinct placement or material variant.
- `Mesh::geometry_id` follows the geometry through `set_mesh()` edits. Releasing and refilling its numeric slot gives the replacement a fresh ID. A stale handle cannot draw, edit or release it.
- `Instance::object_id` travels with the original instance, including after GPU compaction. The selected model and LOD supply geometry and material IDs. `sceneIds.xyz` in [surface.glsl](shaders/surface.glsl) carries object, geometry and material respectively. The [battlefield](../../apps/battlefield/playback.cpp) uses the player ID.
- `PointLight::light_id`, `SpotLight::light_id` and `Lighting::sun_id` travel with their lights. [frame.glsl](shaders/frame.glsl) exposes the primary light and sun IDs in `frameInfo.yz` and the additional lights through `pointLightId(i)`.

## Temporal anti-aliasing

```cpp
engine::Lighting light;
light.temporal_aa = true;
light.render_scale = .75f;
if (cameraCut) app.reset_history();
if (!app.render(camera, draws, {}, light, nullptr, instances)) return false;
```

The [scene interface](../scene/include/engine/scene.h) keeps `antialiasing` as the master switch. Leave `temporal_aa` false for spatial AA. With `render_scale` in [0.5, 1], scene rendering uses the nearest integer dimensions at that fraction of the drawable. The projection retains the drawable aspect ratio. Set a new scale between submissions to implement a dynamic resolution policy. The renderer does not choose the scale itself. With AA off, reduced resolution uses bilinear presentation. The UI always draws at output resolution.

### Supplying motion

- Preserve a unique `Draw::object_id` for each moving draw and a unique `Instance::object_id` for each actor. The namespaces are independent. New objects and ambiguous keys start with spatial filtering. An anonymous ordinary draw can reuse history only for a unique geometry with an unchanged transform.
- [MotionHistory](vulkan/temporal.cpp) snapshots the camera, object and model matrices, original instance records and joint palette. It matches IDs across submissions, including a reordered pose table or an overwritten pose slot. [The vertex shader](shaders/motion.vert) follows the compacted visible index back to the source actor and applies both poses. Changing joint count invalidates previous poses. Keep the joint order within a palette consistent.
- On a discontinuity, set `draw.motion.reset` for the affected submission or supply the affected instance IDs in `InstanceScene::reset_motion`. Clear these inputs after a successful submission. Use explicit resets for teleports. The renderer also rejects large instance jumps and detects large changes in camera position, direction or focal length. Call `app.reset_history()` for an intentional cut, including a nearby one.
- For a deforming `set_mesh` surface, supply one previous local-space position per current vertex in `draw.motion.previous_positions`. The span is borrowed for the render call. Supply positions from the last submitted frame, before skinning. A mesh edit without correspondence, changed geometry or material identity, or an LOD transition rejects old color.
- Mark untrackable shading with `draw.motion.reactive` or `lighting.reactive_sky`. A custom resolve can set `lighting.resolve_confidence` and write confidence in its output alpha. Zero forces spatial filtering, one permits full reuse. The [globe resolve](../planet/view/shaders/sky.frag) reduces confidence where clouds and water move independently of the geometry.

### Per-frame work

1. The first submission after a reset is unjittered. Subsequent projections use a centered eight-sample Halton sequence. Camera jitter, retained matrices and both history pairs advance only after queue acceptance. The light-grid frustum includes the offset. A guard band keeps edge instances available while picking and UI positions remain stable.
2. Standard coverage writes depth, RGBA16F motion and RG32_UINT surface correspondence in one **Depth and motion** pass. Custom opaque coverage and `LightMode::single_pass` use **Motion vectors** against the final scene depth instead. A custom depth replacement without matching geometry falls back to spatial filtering. Uncovered pixels use camera rotation. The [transparency pass](shaders/transparency.frag) runs only with blended draws. It compares the projected motion of each layer with the surface behind it and keeps the lowest confidence at each pixel. Unchanged rigid glass can move with a distant wall or sky. Independent layers lose all trust by half a pixel of relative motion. Changing inputs also require a close depth match for decals.
3. The application resolves its scene, including any packed channels. [Temporal AA](shaders/temporal.frag) reconstructs current color at the native output sample and reprojects into native, unjittered history. It checks cubic filter taps for matching surface tokens and predicted previous depth. A second visible surface moving with an edge can validate a mixed sample. The filter bounds history using the current luminance and chroma neighborhood and reduces reuse during fractional shifts and fast movement. Missing support uses current-frame samples from a wider footprint on newly exposed rigid edges or the [spatial filter](shaders/spatial.glsl) elsewhere.
4. The renderer alternates two native RGBA16F color images and two RG32_UINT identity/depth images, totaling 32 bytes per output pixel before allocation padding. These are separate from a custom effect's HDR history. Changing internal scale preserves the native pair. A drawable size or format change clears both histories. Switching away from temporal AA, changing the frame effect, reloading shaders or releasing assets also invalidates temporal history.
5. [Presentation](shaders/temporal_present.frag) applies a bounded local contrast adjustment to accepted pixels or displays diagnostics. The overlay draws last. Neither presentation nor UI is fed back.

### Distant subpixel coverage

At a grazing angle, jitter can move a sample several metres along a single triangle. The [motion pass](shaders/motion_depth.glsl) evaluates reciprocal depth and the ratio of previous to current clip W at the unjittered render pixel center. Both vary linearly in screen space on one triangle. This keeps the ordinary depth tolerance local to the surface. The decal pass uses the same calculation. The depth buffer used for visibility is unchanged.

A distant pixel can cover several surfaces as jitter moves the sample. [Motion history](vulkan/temporal.cpp) checks both submissions for rigid coverage in their overlapping views. It verifies object identities, mesh revisions, transforms and valid motion records. An added object must be outside the previous view and a removed object outside the current view. For cutouts it also matches the encoded alpha mode, factor, cutoff, texture and UV scale used by the depth pass. Instances, deformation, active draw LOD selection and reactive surfaces keep the ordinary correspondence checks.

A fixed eye maps every depth on a ray together during rotation. For translation, the resolve bounds relative motion along that ray using the previous projection of the current eye and the two inverse depths. With steady built-in shading, a previous tap within 0.75 output pixels of relative motion can share coverage away from the clip planes. At larger separations the filter follows the visible foreground silhouette and checks the two surface tokens and depths individually. It labels blended edge color with the surface whose motion it followed. On translation the filter relaxes the color bounds for that silhouette only while both layers remain in the neighborhood. This lets a newly exposed wall discard the old edge, including on the first step from rest. Even a single mesh can have two distinct depths. The filter reduces history and widens the current footprint where nearby velocities diverge. It interpolates the cubic history taps in square-root RGB and blends the result with current samples in linear RGB. Custom shaders, live probes and changing light keep the conservative quarter-pixel bound relative to the sky.

Camera motion also determines how close to the far plane coverage can be shared. The CPU bounds the change in view depth from translation, rotation of the longest frustum ray and far-plane movement. When this bound is at most 3% of the smaller far distance, steady scenes can use depths up to 96% of the far plane. Larger changes retain the 80% limit. This keeps visible silhouettes near the back of a small scene while protecting the sky when a surface leaves the frustum.

For a turn with the eye in place, the four central history samples identify mixed coverage across surfaces or depths. Single-surface pixels tighten the color limit and reduce reuse between half a pixel and two pixels of motion. A stationary glass layer can share coverage during rotation because every depth on the same ray moves together. The stored overlay bit still protects the next translation or removal of that layer.

Only the built-in path can settle. It checks draw order, packed material inputs, shadow casting, lighting, camera and projection, render scale, graph continuity and shadow atlas updates. It owns a copy of each point and spot light so edits through a reused span are visible. A shading edit clips obsolete colors against the current RGB neighborhood. A fixed view integrates three cycles of the eight jitter phases, then retains the result until an input changes. Across those cycles, sample weights rise from one to eight, stay at eight and fall back to zero. Every phase contributes 16 units. The previous image starts with 28 units, so no single update changes the estimate by more than one eighth of the difference from the new sample. Mixing in one quarter of the wider reconstruction reduces isolated highlights. The renderer still updates motion and correspondence every frame. An unchanged glass composite can settle, but pixels without trustworthy underlying motion retain invalid metadata for later movement. Overlays remain outside the history.

See the [benchmark camera replays](../../docs/RENDER_BENCHMARKS.md#benchmark-flicker-regression) and [globe comparisons](../../docs/RENDER_BENCHMARKS.md#distant-trees-on-the-globe).

### Inspecting reprojection

The interactive `Lighting::temporal_view` choices are `TemporalView::color`, `motion`, `rejection` and `weight`. Diagnostics require temporal AA. For a synchronous readback use `TemporalImage debug` and pass `&debug` after the optional HDR pointer to `app.render(camera, draws, {}, light, nullptr, instances, nullptr, &debug)`. This adds **Temporal capture** and a submission wait. Leave it out of performance measurements.

For a matched offline reference, set `Lighting::temporal_view` to `TemporalView::reference`, enable temporal AA at native scale and call `app.reset_history()` for each pose. Submit the identical scene, camera and lighting for `temporal_reference_grid * temporal_reference_grid` frames (64). Capture the last one. The renderer integrates a uniform 8 × 8 grid of display-linear samples using the existing pair of history images. It skips reprojection, clipping and sharpening. Switching modes, moving the camera or completing a grid starts a new accumulation. The caller must restart on edits to other inputs. [render_bench](../../tools/render_bench.cpp) checks submission continuity and the final grid position.

| Output | Meaning |
| --- | --- |
| `debug.motion` at render size | RG is unjittered current minus previous position in **output pixels**, positive right and down. BA is predicted previous and current log2 view depth at the unjittered render pixel center when the triangle can be extrapolated safely. Sky has zero depth channels. |
| `debug.result` at output size | Linear display RGB before presentation sharpening. Alpha is the actual history weight or the negative of a `TemporalRejection` value. |
| Motion view | Neutral gray is still. Red increases to the right, green increases downward. |
| Rejection view | Green accepts. Gray is cold history, orange is a missing surface or LOD, magenta is depth disagreement, blue is outside the prior frame, yellow is reactive. |
| Weight view | Brighter values mean greater history contribution. Black includes rejected pixels. |

`app.inspect_graph()` reports `previous_temporal` separately from `previous_history`, plus `render_width`, `render_height`, `jitter_x` and `jitter_y`. Jitter is expressed in internal pixels. The [temporal rendering test](../../tests/temporal_rendering.cpp) checks animated permutations, projection, disocclusion, resizing, skipped and failed submissions and all eight light-grid phases. The [coverage test](../../tests/temporal_quality.cpp) compares captured thin lines with an integrated area reference. See the [benchmark procedure](../../docs/RENDER_BENCHMARKS.md#temporal-rendering-measurements) for the moving scenes.

## Clustered forward rendering

Pass borrowed spans through `Lighting::points` and `Lighting::spots`. They only need to live through the call to `render()`. The following lights use world coordinates and linear RGB intensity.

```cpp
std::array lamps{engine::PointLight{{0, 3, -4}, {15, 8, 4}, 6}};
std::array beams{engine::SpotLight{{2, 4, -3}, {20, 24, 32}, 8, {0, -1, 0}, .2f, .5f}};
engine::Lighting lighting;
lighting.points = lamps;
lighting.spots = beams;
lighting.light_mode = engine::LightMode::clustered;
if (!app.render(camera, draws, {}, lighting)) return false;
```

A positive `range` fades the light to zero at that world-space distance. Zero has no cutoff. Local light intensity falls with the inverse of squared distance plus squared `radius`. A zero radius gives inverse-square falloff with a small denominator floor. A spotlight points **away** from its source. Its inner and outer half-angles are in radians, with `0 <= inner < outer <= pi/2`. Intensity scales by the square of the interpolation between the two cone cosines. The engine rejects invalid radii, ranges, directions and cones before acquiring an image.

The separate `PointLight` argument of `render()` remains an always-evaluated primary source. Its default radius of zero retains the original unit softening distance. It does not occupy a list entry. The sun and [local lights](#local-light-shadows) use separate shadow atlases.

| `Lighting::light_mode` | Work performed |
| --- | --- |
| `LightMode::automatic` | Default. Use clustering from 32 finite local lights. Smaller sets evaluate all lights directly. Temporal AA still combines depth and motion when coverage permits. This is a heuristic, and the crossover depends on scene, resolution and GPU. |
| `LightMode::clustered` | Run a camera depth prepass, reduce depth and assign lights, even with an empty table. |
| `LightMode::all` | Evaluate every local light. Reuse the same opaque depth path as clustered rendering when coverage is known. Use this for numerical comparisons. |
| `LightMode::single_pass` | Evaluate every light with the original depth-writing scene pass. Use this for measuring the cost of the extra geometry pass. |

### From camera depth to light lists

1. [The prepass](shaders/depth.vert) draws opaque and masked geometry with the same transforms, skinning, texture coordinates, vertex opacity and [alpha cutoff](shaders/opacity.glsl) as the scene pass. Blended surfaces never occlude. Standard surfaces reuse read-only D32 depth with an equality test. Destination alpha preserves the first opaque winner on equal depths. Transparent draws still test against opaque depth and blend in sorted order.
2. A custom opaque shader may discard arbitrary fragments or write its own depth. It contributes no occluders to the prepass. In a mixed frame the final scene writes depth normally, reusing the physical depth image once reduction is finished. This is conservative even through a hole in a custom surface.
3. The [depth pyramid](shaders/pyramid.comp) stores the maximum of each available 2×2 block, starting at half size and rounding up each dimension through 1×1. Level zero of the full hierarchy is the original D32 image. Reduced levels occupy consecutive ranges in a storage buffer. One clear pixel keeps the full depth range of a tile. Only slices entirely beyond the farthest opaque depth can be skipped.
4. [Assignment](shaders/clusters.comp) uses one workgroup per 32×32 pixel tile and 24 logarithmic camera-depth slices. Each lane tests one point sphere or a sphere enclosing a spotlight sector against the tile frustum. Shared memory turns batches of 32 intersections into masks per slice. Unbounded lights reach every active cell. Each fragment selects its own tile and slice from `gl_FragCoord`. Transparent surfaces can therefore receive distinct lights at different depths in one tile.

[Each frame slot](vulkan/clusters.cpp) owns a growable table with 64 bytes per local light, a pyramid, lists and optional readback storage. The table limit comes from `maxStorageBufferRange`. A cell stores a count and up to 32 nonempty groups of 32 indices, each represented by a base index and a bit mask. Every distribution through 1,024 lights fits. Larger sparse sets can still fit. The tile side doubles as needed to bound list storage to 64 MiB per slot. If a cell overflows or a fragment reaches a skipped cell, the shader evaluates the whole table in order. If the pyramid exceeds the device buffer limit the frame uses the complete table. No light is silently dropped.

### Custom surfaces and verification

Recompile surface and resolve shaders after the frame layout change. The [surface interface](shaders/surface.glsl) includes [light helpers](shaders/lights.glsl). The following code accumulates diffuse incident light. Multiply it by the surface's own response. Call `nextLight` once per iteration. The same loop works in every lighting mode.

```glsl
vec3 n = normalize(worldNormal);
vec3 plane = receiverPlane(world, n);
vec3 illumination = vec3(0.);
LightList list = fragmentLights();
for (uint j = 0u; j < list.count; ++j) {
    uint i = nextLight(list);
    vec3 l, incoming;
    if (sampleLight(i, world, plane, l, incoming))
        illumination += incoming * max(dot(n, l), 0.);
}
```

The table is at set 0 binding 7 and the lists at binding 8. `frameInfo.w` counts all local lights. Points come first, followed by spots. `intensity.w` retains the point count for older point-only loops. `pointLightId(i)` accepts either type. Indices can change as a scene is edited. Use the ID for bookkeeping across submissions.

For an explicit synchronous readback, pass an `engine::HdrImage` pointer to `app.render(camera, draws, {}, lighting, nullptr, {}, &hdr)`. It contains interleaved float RGBA in top-row-first order from the half-float scene target before resolve, AA and UI. Packed effects return the raw intermediate. Capturing an image waits for that submission. Use [the benchmark comparisons](../../docs/RENDER_BENCHMARKS.md#clustered-forward-measurements) to keep readback outside timing samples.

With `profile::Detail::graph`, `frame.previous_clusters` reports the grid, active and occupied cells, total light references, maximum occupancy, overflow and per-slot allocation sizes. The diagnostic counts copy is a separate pass. The CPU reads it after completion using the same submission ID as the GPU timings. Normal rendering skips this copy and readback.

## Local light shadows

The [local shadow atlas](vulkan/local_shadows.cpp) works with point lights, spotlights and the separate primary point light, including on devices without ray queries. Enable it per view. Local visibility defaults to off. The sun has independent settings.

```cpp
engine::PointLight lamp{{2, 3, -1}, {32, 28, 24}, 12, {101}};
lamp.radius = .35f;         // Smooth the inverse-square falloff near the center.
lamp.source_radius = .08f;  // Emitting sphere, in world units.
engine::Lighting view;
view.light_mode = engine::LightMode::clustered;
view.points = {&lamp, 1};
view.local_shadows.filter = engine::LocalShadowFilter::soft;
view.local_shadows.max_updates = 2;
app.render(camera, draws, {}, view);
```

The caller keeps the borrowed light spans alive through `render`. Set `cast_shadows = false` on a light to bypass direct visibility in the rasterizer, path tracer and probe hit shaders. Set it on a draw to remove the draw from the caster list. Independent `source_radius` and `radius` fields let a light have hard shadows even with softened intensity falloff.

| `LocalShadowFilter` | Camera visibility |
| --- | --- |
| `off` | No local depth atlas. Finite emitters still broaden the PBR response. |
| `hard` | One closest-depth test toward the light center. |
| `pcf` | Average nine neighboring depth comparisons. The filter footprint follows the texel size. |
| `soft` | Search for blockers within the emitter cone, then filter a disk whose angular size grows with source radius and blocker separation. Zero source radius gives exactly the hard test. |

[The shader](shaders/local_shadows.glsl) projects every tap onto its own face, corrects depth against the geometric receiver plane and uses a fixed disk pattern for stationary edges. When the search disk fits within one cube face, it can reuse that projection for every tap. Samples outside the physical source cone get one depth correction. The PBR surface integrates specular response over the apparent sphere and uses the corresponding visibility bit for each direction. Toon and zine retain their bands and use the same visibility. `samples` controls the finite-source quadrature and final disk filter (4–64, default 24). The blocker search uses half that count, clamped to 6–24. `near_plane` defaults to 0.01 world units and `bias` to 0.35 projected texels. Casters inside the near plane can be lost. Shadows use a map from the center plus an estimated average blocker depth. Multiple blocker layers, contact details smaller than a texel, very broad sources and spot cone borders can differ from ray visibility. The filter ignores hits inside the emitting sphere. A center map stores only the nearest hit, so it cannot recover a second blocker hidden behind such a hit. Samples beyond a spot projection have no map and return visible.

### Atlas ownership and updates

- The graph schedules **Local shadows** only for dirty tiles. One persistent D32 image contains 8 × 8 tiles. A `tile_size` of 128, 256 or 512 gives a 4, 16 or 64 MiB depth payload. The default is 512. Points use six faces, spots one, and spots with outer half-angles above 1.35 radians use six to avoid degenerate projections.
- The scene reads the atlas after depth rendering. The next writer waits for earlier sampling. The graph preserves clean tiles and clears just the dirty rectangles on reuse. In-flight frame slots retain ownership when the atlas changes size. Only a successful queue submission publishes cache entries.
- Light importance uses peak absolute intensity divided by squared camera distance with a small floor. Ties use light type and ID. Assign unique stable IDs for reorderable lists. An unkeyed light falls back to its ordinal. Reuse requires a matching projection, even if the ID is unchanged. Changing intensity, filter or emitter size alone preserves valid depth. Turning off the atlas releases the cache.
- Edits to meshes, selected LODs, transforms, masked coverage and referenced joint poses invalidate intersecting light regions at both old and new locations. Reordering casters may conservatively trigger updates. Each dirty face culls casters against its own frustum using [GPU visibility](shaders/geometry_cull.comp) or the ordinary CPU fallback. Instance shadows use the far mesh with the current pose. Keep model bounds large enough for all poses. Camera occlusion cannot discard an offscreen caster.
- `max_updates` limits complete dirty lights per frame (1–4, default 4). A point light updates all six faces together. Stable lights can accumulate over subsequent frames. Over-capacity or deferred lights stay lit without a shadow until a valid map is available. Under sustained movement high-priority lights can consume the entire budget. This favors stable selection over cycling through stale projections.
- `app.stats().local_shadows` reports requested, updated, reused and deferred **lights**, newly rendered **faces** and allocated atlas bytes. With graph profiling, `previous_geometry->local_shadows` counts calls, draws, objects and triangles across all dirty faces. Use `--profile-graph` for local pass times. `--profile-shadows` still measures sun cascades.

[Frame uniforms](shaders/frame.glsl) append the primary source, settings and 64 face records at byte 1,616, giving a total of 5,744 bytes. Set 0 binding 13 holds the local depth sampler. The temporal presentation shader reads the filtered image at set 1 binding 1. The light table remains 64 bytes per entry. `lightShape(i).zw` contains the source radius and signed one-based face address. Positive selects a cube, negative a spot, zero means no map and 65 disables visibility for probe rays too. Evaluate `receiverPlane` before divergent light loops so screen derivatives reflect the actual triangle. Pass the result to the normal-aware `sampleLight` overload shown above. The previous four-argument call still works with no plane correction.

See the [local shadow measurements](../../docs/RENDER_BENCHMARKS.md#local-light-shadow-measurements) for fixed-camera comparisons, edge widths and motion tests.

## GPU-driven geometry

Set `Lighting::geometry` per frame. The [benchmark guide](../../docs/RENDER_BENCHMARKS.md#gpu-driven-geometry-measurements) gives commands and measurements for each path.

| GeometryMode | Behavior |
| --- | --- |
| `automatic` | Select GPU lists for 128 or more ordinary draws or 512 or more actors on supported devices. An explicit CPU instance submission keeps the legacy path. |
| `legacy` | Direct ordinary draws and the existing `InstanceScene::submission` path, including the original compute culler when selected. |
| `reference` | Submit every ordinary draw and actor and every eligible caster. Retain LOD, material coverage, depth testing and blend order. |
| `gpu` | Generate camera and independent light-space lists with compute. Honor the supplied opaque rectangles for `Submission::GpuOcclusion`. |
| `hiz` | Additionally test all candidates against the current camera depth pyramid before color. |
| `predict` | Use the preceding pyramid to reduce prepass work, then recover against current depth before color. |

`app.stats().gpu_geometry` requires multi-draw indirect, indirect draw counts, nonzero first instances and a device limit of at least 128 draws per call. Automatic mode falls back on devices without those features or when the combined table exceeds the device storage range. Explicit GPU modes fail before image acquisition on those devices. The two depth-pyramid modes require a prepass and cannot be combined with `LightMode::single_pass`. Explicit GPU modes take over instance submission as well as ordinary draws.

### Selection and storage

- [Resources](vulkan/resources.cpp) suballocates aligned vertex and index ranges from shared buffer pages. Replacing or releasing a mesh retires its old range through the submission timeline. Free neighbors coalesce. An empty page can be released. `stats().meshes` distinguishes reservations, active ranges including retired storage, and allocated page capacity.
- The [table builder](vulkan/geometry_table.cpp) records the transform, stable identities, indexed mesh range, local bounds and material for each object. Equal material data shares a record even across different application IDs. Each timeline slot can reuse compatible ordinary draw groups. It checks mesh revisions, descriptors, material state, shadow participation and transparent ordering, and refreshes changing transforms and IDs.
- The CPU groups source indices by instance model. [Visibility](shaders/geometry_cull.comp) selects an LOD and tests each object against the camera and each shadow tile. The [packing pass](shaders/geometry_pack.comp) compacts each compatible run in input order, with independent command counts, first instances and original indices for pose lookup. [Drawing](vulkan/geometry_draw.cpp) uses `vkCmdDrawIndexedIndirectCount`. A run that emitted zero commands still takes one API call.
- For the built-in surface, capable devices use [indexed texture pages](shaders/texture_table.glsl) of 256 five-map sets. Each submitted slot holds its pages until retirement. Custom shader interfaces remain unchanged. `stats().indexed_textures` reports whether the fast path is available. To exercise per-material bindings on the same hardware, set `RendererOptions::indexed_textures = false`.
- Transparent draws retain stable back-to-front ordering. The separate motion pass replays opaque commands in reverse for equal depth. Motion for generated meshes uses the local vertex index even when another mesh precedes it in a shared page.

An ordinary draw can provide a second mesh in the same local coordinates.

```cpp
draw.lod = engine::DrawLod{proxy, 40.f};
lighting.geometry = engine::GeometryMode::automatic;
```

At a distance of 40 world units or more from the eye to the transformed primary mesh center, the proxy replaces the primary in camera and shadow views. An LOD change rejects temporal history. Previous local positions supplied by the application describe the primary. Instance models use their own near and far draws, pose bounds and threshold. The shadow pass uses their far draw. Do not attach a second `Draw::lod` to either instance draw.

### Depth and recovery

The maximum-depth pyramid is shared with clustered lighting and can run without local lights. Projected bounds include a pixel of padding. Crossing the near plane, a clear texel or uncertain depth keeps the candidate. Custom fragment depth is excluded from occluders and depth rejection. Blended layers can be rejected behind opaque depth and never act as occluders.

Prediction only changes the partial prepass. The renderer projects current bounds through the preceding submitted camera, saves the new pyramid and tests the **entire** current input again. Color clears and writes its own depth, so a newly exposed object can render immediately. Camera rejection never removes a shadow caster. The history buffer and projection advance after a successful queue submit. A history reset, changed render extent or effect, or a frame outside prediction invalidates the hint. `inspect_graph().previous_depth` names the predecessor, or zero for a cold frame.

### Measuring geometry

With profiling enabled, `stats().frame.previous_geometry` is associated with `completed_submission`. Each view reports API calls, nonempty commands, selected object count, detailed instances and triangles before raster clipping. `camera` covers the color pass, `prepass` covers depth or fused depth and motion, and `shadows` has one entry per light tile. Profiling copies indirect counts and commands for the completed slot. Normal rendering performs no visibility readback. Use graph detail to time visibility, compaction and depth reduction separately.

The [geometry tests](../../tests/geometry_rendering.cpp) compare against the unculled path, verify a caster behind the eye, exercise multi-block instance lists, switch LOD, move an occluder away in one frame and test mesh retirement. The [recovery test](../../tests/frame_recovery.mm) forces a rejected submission between two predictive frames.

## Reference path tracer

Link `engine_path_tracer` and include [engine/path_tracer.h](path/include/engine/path_tracer.h) to render a fixed scene on the CPU. Building either graphics or assets enables the library. Only the optional Vulkan comparison needs a window. For a quick run and a lighting comparison see [reference path tracing measurements](../../docs/RENDER_BENCHMARKS.md#reference-path-tracing-measurements).

### One scene for both renderers

[StaticScene](../assets/include/assets/model_scene.h) owns geometry, prepared textures, draws and an optional HDR panorama. Load an `assets::Model` with `assets::prepare_model` or `assets::read_cooked`, then call `engine::StaticScene::from_model(std::move(model), info)`. The call fills `info` with bounds, cameras and lights. A procedural scene can use `add_mesh`, `add_texture` and ordinary `Draw` values. Keep mesh and texture handles local to the snapshot. Zero texture selects the neutral defaults.

For matched views, open the engine with the same panorama or leave both skies analytic. Call `app.upload_scene(scene)` before moving the snapshot into the tracer. It returns draws with GPU handles and shares uploads for repeated instances. An empty result signals a failure reported by `app.asset_error()`. The existing `load_model` API still works independently. [path_trace](../../tools/path_trace.cpp) and [render_bench](../../tools/render_bench.cpp) use the same [camera and light setup](../../tools/bench_scene.h).

```cpp
#include <utility>
#include "engine/path_tracer.h"

engine::trace::Image reference(engine::StaticScene scene, const engine::Camera& camera,
                               const engine::Lighting& lighting) {
    engine::trace::PathTracer tracer(std::move(scene));
    engine::trace::Settings settings;
    settings.width = 640;
    settings.height = 360;
    settings.bounces = 6;
    tracer.render(camera, lighting, settings, 16);
    tracer.render(camera, lighting, settings, 48);  // 64 samples per pixel in total.
    return tracer.image();
}
```

Each call copies the active light values and adds that many samples per pixel. The tracer resets the film on camera, transport lighting, resolution, seed, grid or bounce changes. `set_scene` rebuilds acceleration structures and discards old samples. `reset` clears just the accumulation. Exposure changes only affect display. Read `stats()` for sample, triangle, node, texture and ray counts and material notes. Invalid inputs raise exceptions. Sampling uses the pixel, seed and absolute sample index, so changing batch size or worker count preserves the sample sequence.

### Light transport and output

- A [bounding volume hierarchy](path/bvh.cpp) per mesh and another over instances keep repeated geometry shared. Traversal preserves the ray parameter through affine transforms. Camera rays use the same perspective, near and far planes as Vulkan. Primary samples use shifted Sobol points by default. `pixel_grid` selects a fixed 1×1, 2×2, 4×4 or 8×8 pixel grid for a matched raster comparison.
- The [integrator](path/integrator.cpp) evaluates sun, point and spot lights directly. It samples emissive triangles by area and emission strength and sky texels by luminance and solid angle. Multiple importance sampling combines those samples with cosine-weighted diffuse and GGX visible-normal reflection. Russian roulette starts at the third indirect bounce. The finite bounce limit truncates longer paths.
- A positive `source_radius` samples a uniform solid angle over a sphere seen from the shading point. The shadow segment ends at its near intersection. The estimator preserves the far-field intensity, uses the original range and falloff, and evaluates the spot cone along each sampled direction. A shading point inside the outward-facing source receives no direct light from it. The source has no visible mesh. [Live probe lighting](shaders/probe_light.comp) samples the same distribution. The camera reference always uses ray visibility for shadow-casting lights, regardless of the atlas filter.
- For indirect lighting from shadow-casting sources of zero size, the tracer also samples a direction from one local light and connects its first shadow-casting surface to the current camera path. It converts the light sample density to solid angle at the camera path vertex and balances the two estimates with the power heuristic. This reduces noise from tiny bright reflections near fixtures. It adds traversal work. The [fixture test](../../tests/path_transport.cpp) checks the combined energy against numerical integration.
- The film accumulates in double precision. `image()` returns scene-linear RGB floats, top row first. The beauty image is the sum of `Layer::direct` (visible emission, direct sun, local and mesh lights), `environment` (sky and its first reflection) and `indirect` (two or more surface scattering events). Zero indirect bounces still evaluates direct mesh and sky lighting. `Layer::unoccluded_sky` restores blocked sky samples as a separate diagnostic. `coverage()` returns the fraction of primary rays that hit geometry.

### Scope of the reference

Use a fixed mesh for each instance. Resolve LOD and bake any desired pose before tracing. The tracer rejects custom surface and fullscreen effects. It supports the built-in metallic-roughness model, normal and emission maps, vertex color, alpha masks and stochastic opacity. Unlit color is visible to the camera only. Glass refraction, volumes and live skinning are outside this model. Finest-mip bilinear lookups can differ from GPU filtering. Baked occlusion is omitted because rays evaluate visibility.

The tracer casts local light shadows and lets emissive geometry light other surfaces. Vulkan camera surfaces use unshadowed local lights by default. Enable [local shadows](#local-light-shadows) for direct visibility. Optional diffuse probes can carry mesh illumination. `Lighting::shadows` controls the sun and `Draw::cast_shadows` applies to sun and punctual shadow rays. Geometry still occludes sky and mesh illumination and participates in subsequent bounces. Keep these differences in mind when interpreting the HDR errors. The reference runs without temporal filtering or denoising.

## Diffuse probe lighting

The first [DDGI step](../../docs/RENDERER_ROADMAP.md#ddgi-build-order) is an optional static volume and a world-space lookup. The CPU fill is for validation and offline use. Gameplay can leave `Lighting::probes` empty. The Vulkan device requires no ray tracing extensions for either path. The optional [GPU ray pass](#gpu-probe-rays) requires ray queries.

### Supplying a volume

Link `engine_probes` for the CPU [volume type](include/engine/probe_volume.h) and lookup, or `engine_path_tracer` for the [offline fill](path/probe_fill.cpp). The renderer links the volume library and can consume a supplied snapshot without the path tracer. Upload the same [static scene](../assets/include/assets/model_scene.h) to the renderer before moving it into the tracer. Set the matching panorama when opening the window.

```cpp
#include <utility>
#include "engine/engine.h"
#include "engine/path_tracer.h"

bool draw_with_probes(engine::Engine& app, engine::StaticScene scene,
                      const engine::Camera& camera, engine::Lighting lighting) {
    const auto draws = app.upload_scene(scene);
    if (draws.empty()) return false;
    engine::trace::PathTracer tracer(std::move(scene));
    const engine::ProbeGrid grid{{-1.1f, -.1f, -1.1f}, .2f, {12, 12, 12}};
    lighting.probes = tracer.fill_probes(grid, lighting);
    return app.render(camera, draws, {}, lighting);
}
```

Keep the draws and snapshot across frames. Call `fill_probes` outside the render loop and replace the snapshot when geometry, transforms, emitters, sky or lights change. Moving the camera needs no refill. Use `Lighting::points` and `spots` to share local lights with the tracer. The separate legacy light argument to `render` has no counterpart in the CPU scene. `lighting.probes.reset()` restores ordinary shading. Changing the snapshot or diagnostic view invalidates previous color and temporal AA history on the next accepted submission.

- **Grid.** The origin is the first center of the finest level. Spacing is uniform within each level. See [nested grids](#nested-grids) for scrolling. Each axis needs at least two centers. Linear storage varies X fastest, then Y and Z. Include space for probes on the visible side of exterior faces. Even a covered surface can have all its neighbors inside a solid if the grid only fits the inside of the mesh.
- **Fill.** Each pass casts 64 rotated Fibonacci directions at every active center. The CPU integrator also traces secondary paths, light connections and visibility rays. `ProbeSettings::passes` repeats the offline estimate with fresh rotations. `bounces` counts scattering events after the receiver. Zero still collects sky and first-hit emission. Neither the existing probes nor the camera film feeds this estimate. Worker count does not change the sequence.
- **Data.** Each probe stores a 6×6 octahedral map of incoming irradiance divided by π. Separate RGB channels hold sky misses, reflected radiance and first-hit mesh emission. The last word of each 48-byte light texel holds a cosine⁴-weighted fraction of directions that hit geometry. It follows distance history so changes in brightness cannot change geometric visibility. Hand-authored texels default to open sky. A 12×12 map stores the mean distance and mean squared distance in each direction. Only distance is capped at twice the spacing. The maps occupy 2,880 bytes. A 16-byte [placement](#probe-states) and 16 bytes for [adaptive history](#fast-changes) bring the shared CPU and shader stride to 2,912 bytes. Rebuild shaders and applications together.
- **Lookup.** [CPU](probe_volume.cpp) and [GLSL](shaders/probes.glsl) use the eight corners around the surface biased 0.12 spacings along its geometric normal. Multiply each trilinear weight by a smooth function of the corner's signed distance from the receiver plane. This keeps weights stable across flat walls and gives less weight to probes behind them. For distances beyond the mean, cube the one-sided Chebyshev visibility bound and reject values below 0.1 before normalization. Bilinear taps fold across octahedral seams. Outside the half-cell border the application keeps its fallback. Inside with every neighbor blocked the result is black.
- **Submission.** A [device-local buffer](vulkan/resources.cpp) at set 0 binding 14 uses the ordinary upload command buffer. Both timeline-protected slots can share it. `stats().uploads.probe_volumes` counts successful uploads. The graph reads it in the scene pass. A disabled volume uses an existing buffer for a never-read descriptor. The engine rejects volumes above the device's `maxStorageBufferRange` before acquiring a swapchain image.

### Consuming probe light

The [PBR shader](shaders/scene.frag) applies the receiving material's diffuse color, metallic factor and normal-incidence Fresnel. Probe irradiance replaces diffuse environment light, including the sky gain and geometric visibility already in the fill. Baked occlusion still affects the diffuse environment fallback and specular IBL. Sun, local lights and visible glow are independent of the volume.

Within probe coverage the shader also filters environment reflections. It reuses the visible corners and samples their directional sky visibility toward the mirror direction, shifting toward the normal with squared roughness. A completely blocked lookup suppresses the sky. Above 0.45 roughness the shader gradually adds a broad estimate of reflected surfaces from bounce and emitter radiance, reaching full weight at 0.9. The same split-sum material response applies to both terms. This cannot reproduce a sharp reflection of a nearby object. Outside coverage the ordinary prefiltered environment remains available. See the [component comparisons](../../docs/RENDER_BENCHMARKS.md#ddgi-motion-and-visibility-review).

A custom surface can include `probes.glsl` after `surface.glsl`. Call `sampleProbes(world, unitShadingNormal, unitGeometricNormal)`. Use `probeTotal(result)` when `result.weight >= 0`. For example, [toon](../../apps/sandbox/shaders/toon.frag) applies colored fill to its banded shading and [zine](../../apps/sandbox/shaders/zine.frag) uses its luminance for print tone. Both use the clustered local light list. Effects can opt into `EffectProgram::emissive_parameters` to receive the glowing material's RGB in `materialParams` when `surfaceFlags & 8u` is set. Otherwise those three parameters remain application-defined.

### Measuring the result

Use [the six-scene comparison](../../docs/RENDER_BENCHMARKS.md#diffuse-probe-measurements). These PBR views and corresponding camera layers isolate light at the first visible surface. Their sum reconstructs beauty on opaque surfaces, up to floating-point rounding. The original three-layer film remains available.

| `LightingView` | `trace::Layer` | Contribution |
| --- | --- | --- |
| `direct` | `primary` | Visible emission, sun and local lights including direct highlights |
| `diffuse_sky` | `diffuse_sky` | Diffuse response to sky without another surface hit |
| `diffuse_bounce` | `diffuse_bounce` | Diffuse response to light reflected by other surfaces |
| `diffuse_emitters` | `diffuse_emitters` | Diffuse response to directly visible emitters |
| `reflected_specular` | `reflected_specular` | Remaining reflected specular, including the environment |
| `reflected_sky` | `environment − diffuse_sky` | Only the reflected environment on opaque surfaces |

`LightingView::probe_coverage` returns coverage in red, presence of a visible neighbor in green and clamped weight in blue. Read views from `HdrImage` before exposure and display mapping. Toon and zine previews use their actual resolves. The [CPU tests](../../tests/probe_volume_test.cpp) include independent emitter and reflection integrals, a thin partition, seams, deterministic workers and film independence. [GPU tests](../../tests/probe_rendering.cpp) check pixel parity, slot reuse, replacement, blocked sky, clustered versus all lights and both geometry paths.

## GPU probe rays

[DDGI step 2](../../docs/RENDERER_ROADMAP.md#ddgi-build-order) traces first intersections. By default this leaves the lit frame and any supplied `ProbeVolume` unchanged. Attach a [live update](#live-probe-lighting) for hit lighting and the 0.97 history blend. The [ray inspector](../../docs/RENDER_BENCHMARKS.md#probe-ray-measurements) compares the actual query records with the CPU tracer.

### Opting in

The ordinary renderer and CPU-filled probes work without ray tracing. Set `RendererOptions::probe_rays` **before** opening to request Vulkan [ray queries](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_ray_query.html). The [device selection](vulkan/context.cpp) checks acceleration structures, ray queries, deferred host operations, buffer addresses, descriptor indexing and the vertex format. A device without these features can open the ordinary renderer. Check `stats().ray_queries` before attaching a request. An explicit request on an unsupported renderer fails without submitting a frame.

```cpp
#include "engine/engine.h"
#include "engine/probe_rays.h"

bool start(engine::Engine& app) {
    engine::RendererOptions options;
    options.probe_rays = true;
    return app.open(1280, 720, "Renderer", {}, nullptr, nullptr, options);
}

bool draw(engine::Engine& app, const engine::Camera& camera,
          std::span<const engine::Draw> draws, const engine::InstanceScene& actors,
          engine::Lighting light, engine::ProbeGrid grid, uint32_t rotation) {
    engine::ProbeRayRequest query{{grid, 156, rotation}};
    light.probe_rays = app.stats().ray_queries ? &query : nullptr;
    return app.render(camera, draws, {}, light, nullptr, actors);
}
```

Supply a valid [grid](include/engine/probe_volume.h) in the same world space as the draws. The request is borrowed through `render()`. The caller controls the seed and pass. Increment the pass on accepted updates for a new rotation. With `readback == nullptr`, records stay on the GPU in shared scratch storage. For synchronous diagnostics, point `query.readback` at an `engine::ProbeRayCapture` before rendering. Only a capture waits for the ray results and returns both hits and exact directions.

### Geometry and synchronization

- The [hierarchy builder](vulkan/acceleration.cpp) reads original indexed mesh pages. Each immutable mesh revision caches a bottom-level acceleration structure (BLAS). Repeated placements share it. Edits to generated geometry invalidate the affected BLAS. The top-level structure (TLAS) contains all submitted placements, even outside the camera or shadow range. Ordinary draws use their original mesh and populations use the near mesh, independent of visible LOD.
- [Skinning](shaders/probe_skin.comp) reads the same joint palette as rasterization. A frame slot owns positions and a BLAS per active mesh and pose. A changed palette updates the affected positions and geometry before rebuilding the TLAS. Rigid motion alone changes placement data. [Pose slots](vulkan/probe_skin.cpp) are ordered by mesh size, geometry ID and pose index. Reordering instances alone preserves the skinned geometry. A change to the active set can move vertices, in which case the slot reuses suitable BLAS storage and rebuilds it. Inactive slots retain storage up to the largest active count while the frame has animated geometry. Their cached vertices are invalidated. Animated BLAS sizes of 32 KiB and up are rounded to 4 KiB boundaries to reuse similar sizes. Smaller and static structures keep the exact requested sizes. See the [allocation measurements](../../docs/RENDER_BENCHMARKS.md#animated-geometry-storage).
- Each slot owns the TLAS, descriptors, posed geometry and placement output. The queue shares one set of hit, direction and radiance buffers. The graph orders all prior compute readers and writers before the next overwrite. When a buffer grows, outstanding slots retain the previous allocation until retirement. Static slots reuse the hierarchy, surface table and image bindings. Material changes update the table or descriptors. Opacity mode changes that affect forced opacity, visibility masks and transforms can also require a TLAS build. The engine publishes a newly built hierarchy only after queue submission succeeds.
- The [graph](vulkan/frame_graph.cpp) orders optional skinning, hierarchy construction, tracing and optional diagnostic copies. The builder packs BLAS storage into pages and batches [builds](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBuildAccelerationStructuresKHR.html) into disjoint scratch ranges with barriers between batches and before the TLAS. The 32 MiB batch budget expands for an individual larger build. Asset transfers remain in the upload command buffer.

### Interpreting the records

The [compute shader](shaders/probe_rays.comp) runs one group of 64 lanes for every probe. It rotates a shared Fibonacci sphere using the seed, grid index and pass. The closest eligible triangle wins in either winding. A draw participates when `settings.mask & draw.ray_mask` is nonzero. Masked surfaces use the alpha cutoff. Blended surfaces use a reproducible random threshold keyed by the ray, draw and source primitive. Both use bilinear repeat at mip zero and include material and enabled vertex opacity.

[ProbeRayHit](include/engine/probe_rays.h) is 48 bytes. Index `probe * 64 + lane` uses the grid's X-fastest order. A negative distance is a miss within the requested range. A hit contains world distance, the world geometric normal facing the probe, original winding, ray mask, draw and source triangle indices, object and material IDs and weights for vertices 1 and 2. The remaining weight is `1 - u - v`. Population entries follow ordinary draws. Repeated placements retain their own object IDs. Assign stable IDs in application data when identity must survive submission reordering.

The shared hit buffer costs 3,072 bytes per probe and must fit the device's storage buffer range. Capture or a live update adds 12 bytes per ray for directions. Only capture also needs staging and CPU copies. Inspect `stats().probe_rays` for the last submitted counts, builds, buffer sizes, skinned vertices, surface writes and descriptor updates. `PathTracer::trace_probe_rays` accepts the same settings and optional captured directions. It leaves the camera film unchanged. For animated comparisons, freeze the CPU snapshot to the submitted pose as in the [GPU tests](../../tests/probe_ray_rendering.cpp).

## Live probe lighting

[DDGI step 3](../../docs/RENDERER_ROADMAP.md#ddgi-build-order) adds two compute passes after [tracing](#gpu-probe-rays). The current frame reads the resulting volume directly. [Measurements and reproduction commands](../../docs/RENDER_BENCHMARKS.md#live-probe-measurements) compare the first update, accumulated lighting and the path tracer.

### Requesting a live update

Open with `RendererOptions::probe_rays = true` as [above](#opting-in). A caller can pass an optional fixed volume in `light.probes` for machines without ray queries. A null fallback keeps the usual diffuse sky.

```cpp
bool drawLive(engine::Engine& app, const engine::Camera& camera,
              std::span<const engine::Draw> draws, const engine::InstanceScene& actors,
              engine::Lighting light, engine::ProbeGrid grid, uint32_t rotation,
              bool newScene, uint32_t reserveProbes = 0) {
    engine::ProbeUpdate update;
    update.reset_history = newScene;
    update.reserve_probes = reserveProbes;
    engine::ProbeRayRequest query{{grid, 156, rotation}, nullptr, &update};
    light.probe_rays = nullptr;
    if (app.stats().ray_queries) {
        light.probes.reset();
        light.probe_rays = &query;
    }
    return app.render(camera, draws, {}, light, nullptr, actors);
}
```

Advance the rotation after each accepted update. Omitting `query.update` keeps the intersection-only behavior. Supplying both a live update and a fixed volume fails before drawing. The two optional output pointers have independent costs. `query.readback` returns intersections, directions and, on classified updates, one placement per cell. `update.readback` returns the 64 [radiance records](include/engine/probe_rays.h) per probe, the effective scene changes and an immutable snapshot of the blended volume. Leave both null during play to avoid copies and CPU waits.

### Live probes in applications

Pass `--live-probes` to `battlefield`, `editor`, `player` or `globe`. The option requests ray queries when the renderer opens. Unsupported adapters use the standard lighting path. The option stays off by default. An exported player accepts the same flag. A custom surface needs to [consume the volume](#consuming-probe-light).

Keep an [engine::ProbeSequence](include/engine/probe_rays.h) per continuous scene. Construct it after opening the engine. The sequence checks support, tracks the rotation number and skips rejected or unsubmitted frames. A reset starts a fresh volume on the next accepted update.

```cpp
engine::ProbeSequence probes(app);  // persistent, after opening with probe_rays
// Inside the draw loop, with focus in the same world space as the draws
if (probes.enabled)
    probes.apply(lighting, engine::ProbeGrid::around(focus, 1.f, {12, 8, 12}, 4));
if (!app.render(camera, draws, {}, lighting)) return false;
probes.submitted();
```

- [Siege](../../apps/battlefield/field_probes.h) follows the field in front of the camera at soldier height. Local play and replay work without the optional UDP backend. Interactive matches, scripted captures and network sessions share this setup.
- [Editor and player](../../apps/project/scene_view.cpp) use the same four levels, with a bounded look-ahead. Editor grid lines have a zero ray mask. Each placement keeps a stable ID for each mesh part, even if another entity disappears.
- [Planet](../../apps/planet/main.cpp) enables the volume on foot. The [landscape](../planet/view/landscape.cpp) holds a tangent frame fixed until the viewer moves 128 m, then resets the volume and camera history. The real camera moves inside that frame. The atmosphere, water and material patterns use offsets from the eye. The terrain effect fades back to its authored fill over 24–40 m. Secondary rays use representative terrain and foliage colors and the renderer's environment. The procedural sky, orbit and data-map views keep their existing shading.

### Light the hit points

[Light probe hits](shaders/probe_light.comp) uses the first intersection and the original ray direction. It interpolates attributes on the source triangle, transforms the normal and tangent including skinning, and samples the base color, metallic-roughness, normal and emissive maps at mip zero. For procedural meshes whose normal attributes carry other data, `Draw::ray_face_normal` selects triangle normals for both GPU hits and CPU reference transport. The outgoing direction points back to the probe. The surface returns its own emission and the diffuse and GGX response to direct illumination. Unlit geometry occludes without contributing radiance. Misses sample the analytic sky or the source panorama at the requested environment strength.

The live hit shader and its CPU replay soften the transition to the geometric normal near grazing angles. A tiny interpolation or texture decode difference can otherwise flip the sign of the dot product between the shading normal and the direction back to the probe. Between 0 and 0.025, the two direct-light evaluations blend with a smoothstep weight. Blending responses keeps each channel between the two endpoint values. The independent camera path tracer retains its original shading.

The shader considers the sun, the single point light and all submitted points and spots. A hit can be behind the camera or outside every screen cluster. [Local attenuation and cone weights](shaders/punctual.glsl) are shared with raster shading. Shadow-casting local lights trace to the source center or to a sampled point on the near side of the emitting sphere. Sun queries obey `Lighting::shadows`. A geometric-normal offset limits self-intersection. Masked, blended and non-shadow-casting surfaces remain [ray query candidates](https://docs.vulkan.org/spec/latest/chapters/raytraversal.html) so a shadow ray can reject them. These rays affect probe lighting. The camera samples the separate [local shadow atlas](#local-light-shadows).

### Last-frame probe feedback

[DDGI step 4](../../docs/RENDERER_ROADMAP.md#ddgi-build-order) is enabled by default on a live `ProbeUpdate`. This leaves the ordinary renderer, fixed CPU volumes and intersection-only requests unchanged. Set `update.feedback = false` to keep first-hit lighting. Set `update.adaptive = false` for the original 97% temporal filter. Compare the two using [`--probe-feedback`](../../docs/RENDER_BENCHMARKS.md#probe-feedback-measurements).

When there is compatible history, the hit shader reads the last accepted volume through the same [eight-corner lookup](shaders/probes.glsl) used by camera surfaces. The grid, surface bias, directional moments and visibility threshold are shared. There is no lookup on a miss, an unlit hit or a surface with no diffuse response. Outside the volume or with all neighbors blocked, the indirect contribution is zero.

The previous map already stores irradiance divided by π. At the hit, the shader adds `clamp((1 − F0) × diffuse, 0, 0.96) × previous.total()` to the reflected radiance. Here `diffuse` includes the nonmetallic fraction. The per-channel bound keeps even overbright material tints from amplifying their own feedback. Incoming HDR light stays unclipped. This is diffuse reflection only. The camera's ambient occlusion, exposure and stylization are applied downstream.

A sky miss or visible emitter contributes to its own layer once. When another surface reflects that light on a later update, that contribution belongs to **Bounce**. No additional rays or screen history are used for this lookup. After shading, the blend pass reads the same previous buffer and writes the other volume. A new sequence initializes directly from current observations. For abrupt edits `reset_history` removes stale light immediately at the cost of a fresh noisy sample.

### Probe states

[DDGI step 5](../../docs/RENDERER_ROADMAP.md#ddgi-build-order) runs **Classify probes** before **Trace probe rays** by default on live updates. Use `update.classify = false` to keep the regular lattice from step 4. To reproduce step 5, use a fixed grid with `adaptive` disabled. Disable `classify` as well for step 4 and all three options for step 3. Geometry-only ray requests still use the regular grid.

1. **Survey the center.** The [Vulkan pass](shaders/probe_place.comp) and [CPU reference](path/probe_placement.cpp) use six axial directions and eight cube diagonals. This fixed survey is independent of the rotating lighting rays and their range. It sees the current transforms, posed geometry, masks and alpha cutouts. Partially transparent materials using alpha blending cannot define solid boundaries. Reflected instances use the original outward orientation.
2. **Choose a position.** Nine or more first hits on back faces indicate a solid. Opposite directions keep a single sheet below this threshold. Inside a solid, aim for 0.12 spacings beyond a back face and require 0.08 spacings of clearance at the destination. In free space, only contacts within 0.001 spacings push a probe away on its current side. These target 0.005 spacings and require 0.001. This avoids large movements out of shelter on coarse grids. Snap the displacement to 1/1024 spacing per axis, limit its length to 0.45 spacing, test the segment back toward the exit and survey the destination again. At the destination, at least seven directions must miss or hit front faces. That stricter test keeps a probe that clears one slab from landing inside an overlapping shell. A second wall in the way, a blocked destination or no safe candidate disables the cell. Recheck inactive cells on every update.
3. **Trace and sample.** A [ProbePlacement](include/engine/probe_volume.h) contains a cell-relative offset and one state. **Valid** uses the nominal grid center. **Relocated** uses `grid.center(i) + placement.offset * grid.spacing_at(i)`. **Inactive** contributes no light, stores zero moments and gets no interpolation weight. Ordinary updates skip the 64 primary rays and hit lighting for inactive cells. The placement survey still runs so a cell can reactivate. Explicit ray or update readback traces every slot to preserve diagnostic indexing and CPU replay. The eight candidates and trilinear factors come from the original lattice. Distances, directions and receiver-plane weights use the actual centers.
4. **Reject stale history.** A state or offset change excludes that cell from every previous-volume lookup before hit lighting. The blend then initializes its maps from the new samples. Settled cells outside changed regions keep the usual 0.97 history. A slot owns its placement buffer until its submission retires. A failed submit cannot publish a new placement or volume.

For CPU-only fills set `trace::ProbeSettings::classify = true` before `fill_probes`. It defaults to false for the original offline study. To check the classifier independently, call `tracer.place_probes(settings)`. To isolate ray, material and filter error, pass the captured `directions` and `placements` to `trace_probe_rays`, `light_probe_rays` and `blend_probe_rays`. An empty placement span selects the original grid.

`volume->counts()` returns disjoint valid, relocated and inactive totals for a captured or CPU-filled snapshot. With `profile::Detail::graph`, the GPU copies three counters (12 bytes) per classified submission. Read `frame.previous_probe_states` with `frame.completed_submission` and drain outstanding profiles at the end. Normal play needs no diagnostic copy or wait. `stats().probe_rays.classified` and `placement_bytes` describe the submitted work, independently of those delayed counters.

The survey is a geometric heuristic. Reversed winding, intersecting shells, unresolved holes and thin features between the survey directions can cause mistakes. Quantization reduces jitter but can still put a borderline result one step apart across devices. A fixed coarse grid still has limited spatial resolution. Use [the paired study and probe map](../../docs/RENDER_BENCHMARKS.md#probe-state-measurements) to locate differences.

### Fast changes

[DDGI step 6](../../docs/RENDERER_ROADMAP.md#ddgi-build-order) enables `ProbeUpdate::adaptive` by default. The renderer [compares scene inputs](vulkan/probe_changes.cpp) with the last successfully submitted update. Camera motion, exposure and a change in the random rotation alone leave the light history intact. Use stable object and light IDs so reordering is inexpensive. Anonymous entries use their position in the submission.

The snapshot owns the lighting parameters, material values, mesh revisions, bounds, transforms and current joint matrices. A moved object affects both its old and new bounds. Skinning bounds each joint by its influenced vertices. The motion estimate uses the root mean square of joint travel weighted by triangle area and skin weights. Joints with no weight contribute nothing. The sun, sky and unbounded lights can affect the whole volume. Finite lights use their ranges. The detector also handles additions, removals, shadow visibility and changed alpha coverage.

Each cell stores separate effective sample counts for reflected light, first-hit sky and emission, and distance moments. The observation weight for a count of `n` is `1/n`. Stable cells retain 97% of the previous value. The [per-cell limits](shaders/probe_history.glsl) shorten that window in proportion to the estimated change. Brightness uses relative RGB change and direction uses the chord between unit vectors. The normal window absorbs up to 8% relative change or about one degree of direction change over 33⅓ updates. A 24-minute sun cycle at 60 Hz keeps full history. The sun uses the larger of its peak channel and the environment gain as the brightness scale, so the first faint increase at dawn against a bright sky also keeps history. Abrupt changes can still discard the old signal immediately.

For translation the filter uses a budget of half a cell for reflected light and a quarter cell for distance and first-hit visibility. The same motion can shorten fine levels while leaving coarse levels at 97%. A moving blocker's projected size and distance further scale its effect on bounce. A budget divided by change per update estimates the effective sample count. With one thirty-second of a cell of lamp travel per update that gives 16 samples and 93.75% previous weight. The following weights are the strongest cuts for each kind of change.

| Change at full strength | Previous bounce weight | Previous distance weight |
| --- | ---: | ---: |
| Moving light | 2/3 | 97% |
| Moving geometry | 2/3 | 1/2 |
| Material repaint or nearby indirect change | 1/2 | 97% |
| Abrupt lighting change | 0 | 97% |
| New, removed or replaced geometry | 0 | 0 |

A zero light limit also suppresses the old diffuse feedback for rays from that cell. Moving a finite light leaves first-hit sky and emission stable. Edits to emissive surfaces can show up on the first update. After an edit the filter allows eight updates for reflected changes to propagate. During this time the reflected count grows by half a sample at a time after the first two observations. It then grows the effective count by one per update until reaching the steady weight. A state or placement change always takes precedence. Disabling `adaptive` uses the fixed 97% control and skips scene tracking.

For changes the renderer cannot infer, pass a span of `ProbeChange` entries in `update.changes` for the affected submission. Supply world bounds and a `Kind` from the table. `direct_light` discards only the bounced light affected by a changed light source. `lighting` can also invalidate sky and emission. The default `strength` of 1 requests the full response. A value in [0, 1] scales the observation weight, with the usual 3% as a floor on a mature cell. For pure motion specify `strength = 0` and give `displacement` in world units since the last accepted update. The renderer pads each box by two spacings per level. Edits with a light limit of one sample or less also shorten radiance history out to one more box diagonal. This includes first-hit sky and emission when large surfaces change, while the distance history outside the padding stays intact. After 16 regions, additional boxes merge into nearby entries. These bounds approximate the reach of indirect light. A distant reflection can take longer to catch up. Use `reset_history` when replacing the whole scene.

Inspect `stats().probe_rays` for `adaptive`, `global_change`, `change_regions` and `tracking_bytes` per scene snapshot. A shorter history can make early frames noisier. The [paired motion study](../../docs/RENDER_BENCHMARKS.md#probe-motion-measurements) measures settling, early variation and late flicker separately.

### Nested grids

[DDGI step 7](../../docs/RENDERER_ROADMAP.md#ddgi-build-order) uses one to six scrolling levels. Choose a world-space focus for each accepted frame. A first-person view can follow the eye. An orbit view can follow its subject. For example, reuse [`drawLive`](#requesting-a-live-update) with four levels and add a finer fifth level for close views.

```cpp
bool drawScrolling(engine::Engine& app, const engine::Camera& camera,
                   std::span<const engine::Draw> draws, const engine::InstanceScene& actors,
                   engine::Lighting light, uint32_t rotation, bool closeView, bool newScene) {
    const auto grid = engine::ProbeGrid::around(camera.position, closeView ? .25f : .5f,
                                                {12, 12, 12}, closeView ? 5u : 4u);
    return drawLive(app, camera, draws, actors, light, grid, rotation, newScene,
                    5u * grid.cells_per_level());
}
```

- **Layout.** All levels have the same dimensions. Spacing doubles with each level. Storage starts at the finest level and keeps X fastest within each grid. Use `grid.level(i)` for a single level and `grid.center(index)` and `grid.spacing_at(index)` for a flat index. The example traces 6,912 cells normally and 8,640 up close. Each still gets 64 lighting rays per update. Retaining a cell saves its history, without skipping its rays.
- **First zoom.** Set `update.reserve_probes` to the largest expected live cell count before warmup. Use it for at least two accepted updates so both history volumes and each frame slot have room. The example reserves 8,640 cells and traces 6,912 until zoomed. This moves allocation cost to startup. The default is zero, so storage grows on demand. The reservation does not change history, active byte counters, dispatch size or diagnostic readback sizes. It must fit device limits.
- **Scrolling and zoom.** Centers snap to a common world lattice. Each absolute cell index is multiplied by the spacing once. This keeps a retained center in exactly the same position even with decimal spacing far from the origin. [ProbeOverlap](probe_volume.cpp) maps integer cell coordinates to the preceding level with equal spacing and dimensions. A zoom can change the level number while retaining the same positions. Newly exposed cells initialize from their own observations. Feedback skips missing corners and can use a coarser overlapping level. Check `levels`, `retained` and `exposed` in the submitted stats. The counts describe lattice overlap before placement and lighting checks.
- **Lookup.** The [CPU](probe_volume.cpp) and [GPU](shaders/probes.glsl) normalize the visible corners independently at each level and blend across a band up to two cells wide. The unsnapped focus moves the blend continuously. Each level eases its interpolation weights away from a departing column before a scroll. At the crossing, both sides use the same world centers. Visibility still uses the original receiver. Blocked levels contribute black. Outside the coarsest level the regular sky fallback applies. Use `LightingView::probe_levels` to see the contributing levels in the realistic shader. The [camera study](../../docs/RENDER_BENCHMARKS.md#scrolling-and-zoom) includes the color key.
- **Limits.** Spacing, bounds and the total storage range must be representable. Scrolling coordinates beyond 2²³ spacings from world zero are rejected. Feedback uses a fused multiply-add to subtract the exact lattice origin before adding the ray displacement. Scene vertices, visibility queries and contact offsets still use single precision. Use a consistent local origin when the scene needs finer precision. A CPU-filled volume is an immutable snapshot and only moves when replaced.

### Accumulation and lifetime

[Blend probe volume](shaders/probe_blend.comp) stages the 64 observations in workgroup memory. One group writes each probe. The 6×6 map stores normalized cosine-weighted sky, reflected light and emission separately. The 12×12 map stores mean distance and mean squared distance with cosine-to-the-32nd weights. Misses and longer paths use twice the grid spacing for distance. The shader clamps the second moment to at least the squared mean to avoid negative variance from rounding.

Each field starts at its first observation. Steady updates use `0.97 × previous + 0.03 × observation`. The [frame graph](vulkan/frame_graph.cpp) orders optional placement, tracing, shading and blending before the [shared lookup](shaders/probes.glsl) in realistic, toon and zine materials. The graph orders the previous write before hit lighting with feedback enabled and before blending in both modes.

- The renderer [alternates two volumes](vulkan/probe_update.cpp) even with one frame in flight. Queue acceptance advances history. A rejected submission leaves it intact. Slot ownership and compute barriers protect buffers still in use.
- Changing the seed, mask, ray limit, dimensions, feedback, classification or adaptive mode starts fresh and resets temporal anti-aliasing. Moving a fixed grid does the same. Scrolling and zooming preserve history if at least one cell still matches at the same spacing. A successfully submitted frame without a live update breaks the sequence. Camera cuts affect screen history only. For a new scene on the same grid, set `update.reset_history` for its first accepted update.
- `stats().probe_rays.history_submission` identifies the source submission, or zero on initialization. With a nonzero source, `feedback_enabled` distinguishes a previous-volume lookup from blending alone. The queue shares 64 × (48 hit + 12 direction + 32 radiance) bytes per probe across all slots. Each of the two volumes adds 2,912 bytes per probe. Classification adds a 16-byte header and 16 bytes per probe in each slot. With two slots the steady active arrays occupy `11,744 × cells + 32` bytes. These figures exclude acceleration structures, material data, allocation overhead and optional diagnostics.
- [CPU replay](path/probe_fill.cpp) can shade the captured directions independently with `PathTracer::light_probe_rays(settings, light, directions, primary, previous, placements, capture.changes)`. Pass the preceding compatible snapshot for feedback, or `nullptr` for the first observation and the control. Pass the same `capture.changes` as the final argument to `blend_probe_rays` for adaptive replay. Omitting it selects the fixed history filter. Passing the GPU observations to `trace::blend_probe_rays` instead isolates convolution and history errors from material and intersection differences. See the [CPU](../../tests/probe_update_reference.cpp) and [Vulkan](../../tests/probe_update_rendering.cpp) tests.

## Directional shadows

The default is a single 2048² depth map centered on `Lighting::shadow_center`, initially (0, 2, 0). Setting `Lighting::cascaded_shadows` reuses that allocation for three 1024² tiles. Two camera-relative tiles cover the foreground. The third covers the original world extent at lower resolution. `shadows = false` disables all three.

The [shadow pass](vulkan/passes.cpp) clears the atlas once and uses a different viewport, scissor and split index for each tile. The [projection](shaders/frame.glsl) snaps the camera-relative centers to light-space texels. The [receiver](shaders/surface.glsl) blends across depth boundaries and clamps the 3×3 filter to the current tile. The tradeoff is more geometry work and coarser distant shadows in exchange for finer detail near the camera. [Cinder Gate](../../research/PLAYABLE.md) compares the two paths.

For each ordinary mesh, [ShadowTile](vulkan/shadow_tile.h) projects the transformed local bounds onto the two light axes. A completely separated interval skips the draw. The test allows a texel for snapping and keeps the full depth range, including off-camera casters. The legacy path retains whole instance batches. GPU geometry tests each instance sphere against each tile independently. Set `Lighting::cull_shadow_casters = false` to compare against the full draw list.

Call `app.enable_profiling(profile::Detail::shadows)` before the first draw for per-tile measurements. `app.stats().frame.previous_shadows` contains the completed submission's tile count, draw calls, triangle counts and masked subsets. Triangle counts include instance multiplicity before clipping. GPU durations are optional when the queue lacks timestamp support. With shadows disabled, the count is zero and there is no shadow duration. The default profiler requests only the frame's timestamp pair. Use `profile::Detail::cpu` for CPU scopes and instance counts without GPU timestamp commands. Select the detail level before the first frame and keep it for the session.

## Add a material

Put a fragment shader in your app. This example reads a per-material color and mixes it with the textured base color using a per-frame weight.

```glsl
#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"

void main() {
    vec3 base = texture(albedo, texCoord).rgb * color.rgb;
    pixel = vec4(mix(base, materialParams, effectParams[0].x), 1.0);
}
```

Compile it alongside the app. The [CMake helper](CMakeLists.txt) adds the engine's shader include directory and tracks included files. Each source needs a unique filename within the output directory.

```cmake
set(output_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
engine_compile_shaders(my_shaders "${output_dir}" shaders/tint.frag)
add_dependencies(my_app my_shaders)
target_link_libraries(my_app PRIVATE engine)
target_compile_definitions(my_app PRIVATE MY_SHADERS="${output_dir}/")
```

Register the compiled shader when opening the window. The first entry has slot 1. Slot 0 always selects the engine defaults.

```cpp
constexpr engine::EffectId tint{1};
const std::array programs{engine::EffectProgram{MY_SHADERS "tint.frag.spv", {}}};
engine::Engine app;
if (!app.open(960, 540, "Tint", programs)) return 1;
auto draws = app.load_model("assets/block.gltf");
if (draws.empty()) return 1;
draws[0].material.effect = tint;
draws[0].material.parameters = {0.1f, 0.8f, 0.7f};
draws[0].position.z = -3;
engine::Lighting frame;
frame.parameters[0][0] = 0.75f;
engine::Input input;
while (app.poll(input) && !input.pressed(engine::Key::Escape)) {
    if (!app.render({}, draws, {}, frame)) return 1;
}
```

## Passes and data

| Input | Meaning |
| --- | --- |
| `EffectProgram::surface` | Path to a fragment shader using [surface.glsl](shaders/surface.glsl). Write linear color to `pixel.rgb` and coverage to `pixel.a`. Opaque surfaces write 1. The built-in surface uses [opacity.glsl](shaders/opacity.glsl) for alpha factors and mask cutoffs. The cleared background has zero alpha. |
| `EffectProgram::resolve` | Path to a fullscreen fragment shader using [resolve.glsl](shaders/resolve.glsl). Read `hdr` and output linear display color. The swapchain converts to sRGB. The helper exposes `toneMap`, `skyDirection` and `sceneOffset`. The latter reconstructs the eye-relative position from `sceneDepth` (binding 4, cleared to 1). |
| `EffectProgram::history` | A custom resolve can sample the preceding submitted scene through `previousHdr` when `historyValid()` is true. See [Render graph](#render-graph). |
| `Lighting::effect` | Selects the frame's default surface and its single fullscreen pass. An empty shader path inherits the corresponding stage from slot zero. |
| `Material::effect` | Overrides just that draw's surface. Reset the optional to inherit the frame selection. Draw order is preserved. |
| `Material::parameters` | Three floats, exposed to the surface shader as `materialParams`. |
| `Lighting::parameters` | Eight four-float vectors, shared by all draws and the fullscreen pass as `effectParams[0..7]`. The remaining lighting inputs are in [frame.glsl](shaders/frame.glsl). |

For non-color data, set `EffectProgram::packed` to true and supply both stages. The [Breakers surface](../../apps/sandbox/shaders/zine.frag) stores tone, ink, layer and signed depth for its [matching fullscreen pass](../../apps/sandbox/shaders/zine_resolve.frag). The engine rejects per-draw overrides in a packed frame and rejects packed effects on individual materials.

Use trusted SPIR-V built for these interfaces. Pipelines are created at startup and reused across ordinary resizes and `release_assets()`. Keep the compiled files available for display format changes. The renderer builds opaque and alpha-blended pipelines together. The built-in depth-only pass uses a separate fragment shader for cutout shadows.

Call `Engine::reload_surface(path)` between frames to replace the default surface with a compiled fragment shader. Use a fresh path for each candidate and retain the active file until replacement succeeds. A failed load or pipeline creation returns false and leaves the previous pipeline in use. Pass an empty path to restore the built-in surface. The renderer waits for submitted work before retiring the old pipeline. The [editor](../../docs/EDITOR.md#edit-a-surface-shader-during-play) handles file watching and GLSL compilation.

## Instanced draws

Pass an optional `InstanceScene` as the sixth argument to `Engine::render`. The spans must stay valid through the call. See the [battlefield viewer](../../apps/battlefield/main.cpp) for an example.

- Group compatible materials and meshes into `InstanceModel` entries. Each has a near and far draw, a sphere centered at `(0, center_y, 0)` and a distance at which the far mesh takes over. Size the sphere to contain both meshes through every pose, including draw-local transforms.
- Each `Instance` supplies position, yaw, positive uniform scale and indices into the model and pose tables. Keep the instance array intact. The renderer builds separate index lists per model and detail level. The shadow pass uses the far mesh for every caster, including off-camera objects. Set `Lighting::shadow_extent` to the desired half-width in world units.
- For [skeletal animation](../../docs/ANIMATION.md), supply a flat array of skinning matrices ordered by pose then mesh joint. Set `joints` to the imported palette size. The scene, depth, motion and shadow passes blend up to four normalized influences from `JOINTS_0` and `WEIGHTS_0`. The renderer checks all active indices on both LOD meshes before submission. Leave `joints` at zero and the matrix span empty to display the original geometry.
- `Submission::Instanced` runs frustum and distance tests on the CPU. `Individual` issues one draw per surviving object and `Indirect` submits CPU-built indirect arguments. `GpuCull` compacts indices and fills indirect counts in a compute pass. `GpuOcclusion` also tests the supplied opaque XY rectangles. Each rectangle must lie entirely inside actual opaque geometry. The renderer only rejects bounds fully behind its silhouette.
- Enable profiling before drawing. `stats().frame.previous_instances` reports the completed submission's supplied, visible and near counts, draw calls and device buffer bytes. The GPU timestamp pair has the same delay. The draw count includes scene, shadows, resolve, optional edge smoothing and any indirect calls whose instance count is zero.

## Verification

The [headless compiler test](../../tests/render_graph.cpp) checks dependency errors, ordering, pruning, transitions and lifetime overlap. The [storage test](../../tests/graph_storage.cpp) reads back three logical colors from two physical images. The [history test](../../tests/graph_history.cpp) reads the preceding animated pose through a real resolve shader, including with two slots and uncaptured frames between reads. It also checks the timing sequence, rejected submissions and invalidation. The [identity test](../../tests/scene_ids.cpp) compares shader output through draw, model, light and instance permutations across all five submission modes.

The [independent test](../../tests/effects.mm) uses a [flat material](../../tests/shaders/flat.frag) and a [channel swap](../../tests/shaders/swap.frag). It checks rendered pixels, invalid IDs, missing shader files and scene release. The [recovery test](../../tests/frame_recovery.mm) injects rejected submissions and device loss after acquiring real images. The effects test requires macOS. The instance, material pixel and submission recovery tests also run on a Windows desktop with Vulkan. The [shadow bounds test](../../tests/shadow_tile.cpp) runs without a window or GPU.

```sh
cmake --build build -j
ctest --test-dir build -L desktop --output-on-failure
```

During milestone 4.5, six PBR captures matched their pre-change PNGs byte for byte on the Apple M5. Across three toon and twelve Breakers captures, the largest channel difference was 1 out of 255. At most 2,191 of 2,073,600 pixels changed in a frame. The [renderer smoke test](../../tests/render_smoke.mm) also switches between styles and checks that two resizes leave the pipeline creation count unchanged.
