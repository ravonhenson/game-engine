# Handoff: planet work

Temporary notes for whoever continues. Delete when no longer needed.

## Rules from the owner

- **Never commit, push or touch the remote.** Leave work uncommitted, summarize it and stop for review after each step.
- This is a reusable engine for many games (MMO, survival, FPS), not a demo. Anything a second game would need goes in `engine/` with tests. Gameplay rules (speeds, swimming, wading) stay in apps and games, never in engine code or cameras.
- Do not water down the world because a gameplay feature is missing. Preserve physical river depths.
- Do ordinary housekeeping without being asked. Keep messages short and give copy-paste PowerShell commands.
- Say plainly what was not tested.

## State

Everything is uncommitted on `main`, on top of `2492708`. All 62 tests passed on Windows with Vulkan synchronization checks. A separate graphics-off asset build passed 20 tests. The planet and physics targets passed with `-DENGINE_BUILD_GRAPHICS=OFF` before the collision changes. That configuration has not been rerun since. Mac and Linux are untested. `stash@{0}`, if present, belongs to the owner. Leave it alone, and `build/planet/` too.

Read [Planets in ARCHITECTURE.md](docs/ARCHITECTURE.md#planets) first.

| Where | What |
| --- | --- |
| `engine/planet/` | Generation, `Surface` (exact ground, water, rivers), `Region` (physics of one hex), `Regions` (movers crossing hexes) |
| `engine/planet/view/` | `Viewer`, `Landscape` (streaming and drawing), ground and sky shaders |
| `apps/planet/` | The editor only: panels, data maps, orbit camera, test character |
| `tests/planet*.cpp` | `planet`, `planet_walk`, `planet_regions` (headless), `planet_view` (a small game using engine libraries alone) |

## Build and test

`cmake` and `ninja` need the Visual Studio environment. From the repository root in PowerShell:

```powershell
cmd /c '"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" && cmake --build build\win --parallel'
ctest --test-dir build\win -j 6 --output-on-failure
.\build\win\globe.exe
```

Use `.\build\win\globe.exe --coast` or `.\build\win\globe.exe --hills` for full level 8 scenic starts. Tab restores the controls. Both support `--seed N` and `--preview file.png`. Standard captures and `--walk` captures use level 6. Format with the clang-format that ships with Visual Studio.

## Facts that are easy to break

- `engine_planet` must give identical bits on every machine: only `+ - * /`, `sqrt` and `floor`. No `sin`, `exp` or `pow`.
- `tests/planet_walk.cpp` holds a checksum of the ground. An intended change of shape must update it. Edited saves now record `surface_version` 1. Preserve compatibility when changing ground shape.
- The cell grid is bent. Use `Surface::to_grid` and `from_grid` between places and cells. Gameplay hexes (level 6) are not bent.
- All ground tiles in a `Region` form one compound body. Separate bodies make characters catch on the joins.
- Ground is built on another thread and uploaded within a time budget. Released meshes are freed gradually. Doing either at once causes visible hitches.

## Ready for review

Cross-hex collisions are implemented. Planet regions enable solid characters and simulate temporary copies of nearby movers for one tick. Fixed bodies stay local. Tests cover a shared edge, a three-hex corner, a pushed crate, sphere impacts and cleanup. Dense crowds and multi-body stacks across borders have not been tested.

The horizon calculation now keeps the whole visible surface in orbit. Distant water uses smooth lighting and a soft glint broken up by planet-relative noise. The editor sun still follows the camera in orbit.

## Clouds, stage 3 ready for review

1. The editor enables seeded clouds in World by default. Toggle Clouds to compare. Games opt in with `Landscape::frame(viewer, sun, true)`.
2. The sky shader samples a volume from 1.7 to 3.9 km on the default planet. The renderer exposes scene depth to stop at opaque surfaces. All 45 Windows tests passed, including images with and without clouds from orbit and above, inside and below a front. A 640x400 descent on an RTX 4070 SUPER added about 0.7 ms per GPU frame. Full editor performance and mountain intersections still need review.
3. Wind now moves clouds and their soft shadows across land and water. Pass elapsed seconds as the fourth argument to `Landscape::frame`. The editor's Wind slider goes from 0x (paused) to 20x. Previews stay at time zero. All 45 Windows tests passed, including repeatability and shadow alignment. At 1280x800 on an RTX 4070 SUPER, the level 6 test scene with terrain settled added about 1.3 ms in orbit, 7.3 ms at 2.8 km and 3.4 ms at 100 m for clouds and shadows together. Full level 8 editor performance remains unmeasured.

## Terrain appearance ready for review

World view blends soil, low grass, stone, sand and snow by moisture, slope and exposure. Tree canopies now come from separate meshes. Rivers taper with distance according to width and disappear between 2.5 and 12 km. The Rivers data map, generation and physical water depths are unchanged. All 45 Windows tests passed, including a river visibility check at 400 m and 15 km. Visual checks used level 6 previews.

## Shared distance haze ready for review

Planet resolve now applies haze once to all opaque surfaces before clouds. The planet view test checks objects at 5 m, 2 km and 12 km, plus a clear orbital view. All 45 Windows tests passed. The orbital and walking previews changed by at most one value per 8-bit channel.

## Trees accepted for now

Owner feedback is that the current trees and forests are just good enough to move forward. They still need substantial improvement. Revisit them in a future pass.

Seeded pines, broadleaf trees, acacias and tropical trees use shared site IDs in `engine/planet/forest.cpp`. Trunks collide in Region. Tree batches stream with terrain, switch between three levels of detail, fade at 870–1100 m and cast shadows nearby. Branches and crowns are visual only. Spot checks in three dense level 6 scenes with clouds at 1280x800 on an RTX 4070 SUPER ranged from 9.8 to 17.7 ms per GPU frame. Also checked a full level 8 savanna walking preview.

## Renderer roadmap

Stage 1 of [the six-stage renderer roadmap](docs/RENDERER_ROADMAP.md) is implemented. Stop for review before Stage 2, the render graph with explicit previous-frame history. A recycled frame slot is typically two submissions old. It cannot stand in for history.

The renderer defaults to two frames in flight with timeline-based reuse, deferred mesh deletion and independent upload and graphics command buffers on one queue. Use `--frames-in-flight 1` on `globe`, `render_bench` or the offline `battlefield` replay for comparison. Match delayed profiler results by `completed_submission` and drain the final samples. See the [implementation notes](engine/renderer/README.md#frame-lifecycle) and [measurements](docs/RENDER_BENCHMARKS.md#frame-scheduling-comparison). The Windows replay benchmark now builds independently of the Unix live sessions.

## Renderer benchmark scenes

Use [the benchmark guide](docs/RENDER_BENCHMARKS.md). Run `.\build\win\render_bench.exe bistro` from the repository root, or `.\build\win\render_bench.exe sponza --benchmark` for fixed-camera GPU timestamps. Local, ignored `build/benchmarks/` holds the original archives, notices, converted Bistro scenes, three cooked scenes and six Khronos controls. Keep these out of game exports. The full Windows tests stay offline.

Use `.\build\win\render_bench.exe bistro --no-validation` to fly through the street with validation overhead removed for that process. Add `--benchmark` to measure the fixed view, or `--profile-shadows` for a per-tile breakdown. Add `--no-shadow-culling` for the reference path. Tests, the editor and the other applications retain validation by default.

The renderer now rejects ordinary meshes that cannot overlap a directional shadow tile. Instance batches still use their full shadow range. Across four alternating pairs on the RTX 4070 SUPER with validation off, median GPU time fell from 2.91 to 2.26 ms on Bistro and 4.09 to 3.51 ms on Sponza at 1280×720. The six Sponza cameras and the Bistro street matched the original captures exactly. Single-map benchmark models now center the light on their bounds so the small material controls can actually cast shadows. See the benchmark guide for caveats and measured CPU costs.

Run `.\build\win\globe.exe --zoom-bench --gpu-timing --no-validation --frames-in-flight 2` for frame pacing. Repeat with one slot. The paired runs reached 5.47 m. Frame intervals centered on 13.3 ms in both modes. Longer runs still need investigation of occasional slot waits and terrain streaming spikes. Adding a second slot permits overlap but adds memory, and does not address temporal edge shimmer.

The scenes exposed the fixed descriptor limit, an expensive staging copy, absent mask and blend support, and blurry oblique surfaces. The renderer now allocates descriptor pools on demand, prefers cached coherent transfer memory, uses alpha-aware passes and enables hardware anisotropy. Glass transmission, local reflections, shadows from point lights and temporal stability need further work.

## Asset pipeline

All five asset priorities are implemented. See [the guide](docs/ASSETS.md) for regeneration, import limits and API details. Active glTF scenes retain mesh instances and node transforms. New model selections use Imported materials in the editor and player. Old scenes default to Inspector. Failed loads expose the asset and failing dependency. Full mip chains, offline BC compression, a GPU texture budget and frame-batched transfers are active. The cooker writes version 3 `.emodel` and `.etex` files and reads version 2. `package_game --cook` rewrites the exported copies of scenes that use Mesh components. Use source export for runtime-only references.

The ready-to-run Armory project combines Gatehouse and Zine assets already in this repository. Run the first command to compare source and cooked at the same camera angle. Press Tab to switch. Check **Isolate selected node** to see the center armor alone. The second command launches the cooked player with no project argument.

```powershell
.\build\win\asset_viewer.exe .\build\win\asset-sample\assets\armory.gltf --compare .\build\win\asset-release\assets\cooked\1.emodel --focus 5
.\build\win\asset-release\player.exe
.\build\win\editor.exe .\build\win\asset-sample
ctest --test-dir build\win -R "asset_|cooked_|embedded_model|texture_test|project_material|frame_recovery|render_inputs|material_pixels" --output-on-failure
```

The Windows Release suite passed 62 tests. An independent graphics-off asset build passed 20. All 20 repository models and seven images cooked and reopened. The project-linked lossless export matched editor Play and source player captures byte for byte. The compressed Gatehouse test reduced allocated texture memory by 53.8% on the RTX 4070 SUPER with a mean absolute RGB difference of 1.002/255. macOS and Linux are untested. The importer supports opaque, masked and blended triangles with UV0. The separate rig loader still targets the first mesh. Keep engine performance and image quality ahead of decorative work.

## Next, stopping for review after each

1. Review local updates and streaming. The level 6 graphics test rebuilt 2 of 216 terrain patches for one pad and zero for a building-only edit. Two runs measured 23 and 35 ms for the pad while other tests were running. This is a spot check. Measure full level 8 frame times and memory before setting budgets.
2. Review world interaction. Click ground in World view for a green or red 12 m radius preview below 3 km. Click a tree trunk or building within 128 m to target it. Existing pads are outlined in gold. The editor and headless simulation use the same placement and removal commands.
3. The owner accepted the first procedural rendering pass for now. The owner's example uses warm sunlight, cool shade, teal to blue distance haze, low mist and a soft horizon. The engine applies that palette in linear color before tone mapping. Check the full level 8 coast and hill views above.
4. Review engine character physics. World::set_vertical_motion takes one tick of local vertical motion. Regions scales buoyancy and vertical drag by immersion from Surface::submersion. The viewer supplies sample coefficients and a grounded Space impulse. Run `.\build\win\globe.exe --walk --coast` and hold W toward deep water. The test cylinder should settle with its feet about 1.2 m under water. All 47 Windows tests passed, including impulse, landing and floating checks. The shoreline preview was checked, interactive movement was not.
5. Prioritize renderer performance and image quality. Defer day/night and gameplay features. Run `.\build\win\globe.exe --zoom-bench` for a level 8 zoom in and out. At 1280x800 on the RTX 4070 SUPER, the old per-patch queue waits left the camera at 558 m when the benchmark reversed. Batching generated meshes reached 5.47 m with spatial anti-aliasing enabled. The 95th percentile CPU time in Landscape::follow dropped from 12.69 to 2.14 ms. Single runs on the default seed. Check manual zoom, different terrain and temporal shimmer separately.

## Persistent edits accepted for now

Persistent terrain edits are accepted for now. Select dry land in the globe editor, place a 12 m radius pad, save to `globe.world` in the working directory, reopen with Load and use Visit pad. Remove pad restores the ground after removing its shelter. Save explicitly before generating another planet or exiting. Live edits now keep generated arrays and the landscape. The spatial index covers 512 m bins and rebuilds on each edit. Saving and loading still use whole files. Edits wait for pending terrain work. The renderer batches changed mesh transfers into the next frame.
Buildings tied to saved foundations. Run `.\build\win\globe.exe --shelter` for an unsaved walk-in example. Esc returns to the editor. Build shelter, Remove shelter and Visit pad act on the selected pad, defaulting to the most recent one. Saves with buildings use format 3. The shelter is a basic example built from solid boxes.
Persistent cave pockets are accepted for now. Run `.\build\win\globe.exe --cave` and walk forward. Esc returns to World edits. Select dry land and use Dig cave here, Visit cave, Extend last by 5 m or Fill last. Save explicitly. Version 4 stores separate cave records. Straight pockets are 6 m deep and extend from 5 to 15 m. Freeform carving, branching, flooding, and underground lighting remain future work.

## Construction controls accepted for now

The current foundation controls are enough to move forward. Different games need to expose construction at multiple scales, from a strategic map to a local editor or on-foot placement. Keep the same saved edits accessible from each. Let the game choose the camera, controls and placement rules. Revisit footprint previews and visibility at each scale later.

## Future decorative work

- Grass, shrubs, flowers and scattered rocks.
- Water now has animated wave shading, downstream river flow, shallows, wet sand and broken foam. Inspect motion at grazing angles. Physical water heights remain fixed. Reflections approximate the sky. Future options include displaced surfaces and reflections of nearby objects.

## Known gaps

- Water response covers character buoyancy and vertical drag only. Rigid body flotation, currents, cursor lock and day and night remain open.
- The first switch to a data map freezes for about half a second. A new planet causes a hitch of about 55 ms.
- Data maps are still soft-edged. Some mountainsides are steeper than 45 degrees, which characters cannot climb.
