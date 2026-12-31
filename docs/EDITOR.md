# Scene editor

Use the [macOS graphics setup](../README.md#macos-graphics-build), then run `./build/editor`. Choose a project folder or use **New Folder** in the picker to start a game anywhere on disk. **Project…** switches projects. A new game starts with a camera, sun, ground and spinning cube.

You can also start from the terminal in the engine repository.

```sh
cmake -S . -B build -DENGINE_BUILD_GRAPHICS=ON -DENGINE_BUILD_PROJECTS=ON -DENGINE_BUILD_TOOLS=ON
cmake --build build --target editor player game_project --parallel 6
game="$HOME/Games/My Game"
./build/editor --new "$game"
```

Use `./build/editor "$game"` to reopen it. Creation requires a new or empty folder.

## Edit and play

1. Choose **Add entity → Sphere**, then drag its green Y handle. Change **Color**, **Metallic** and **Roughness** in the inspector. Select **Sun** and drag **Intensity** to see how it affects both objects.
2. Select the cube and press **Play**. Drag **Spin → Speed**, press **Pause**, change the material, then press **Step** to advance one tick. **Scene view** lets you fly around the running game. **Game** returns to its camera.
3. Press **Stop** to return to the authored scene. Runtime changes are temporary. Make the edits you want to keep in edit mode and press **⌘S**.
4. Open `scenes/main.scene` in your text editor. Change the cube's `Speed = 45` to `Speed = -90` and save. Watch it reverse during Play. Try an out-of-range speed and fix it. The status bar reports the error and the last valid scene stays visible.

| Control | Action |
| --- | --- |
| Left click | Pick an object in the viewport or hierarchy |
| Drag a hierarchy row | Drop on another row to parent it, or on the scene filename to detach it |
| G, R, T | Move, rotate or scale by dragging a colored axis |
| N or Snap | Toggle snapping for handle drags. Right-click **Snap** to change increments |
| Right drag, WASD, Q/E, Shift, wheel | Look, fly, descend or ascend, move faster, zoom |
| F, C | Frame the selected object or reset the editor camera |
| ⌘N, ⇧⌘S | Create a scene or save a copy of the open scene |
| ⌘D, Delete | Duplicate or delete the selection |
| ⌘Z, ⇧⌘Z, ⌘S | Undo one edit, redo, save |
| Tab, Esc | Toggle panels, cancel a drag, stop Play or clear selection |

Set the game camera by selecting **Main Camera → Align to current view**. Use **Guides** to toggle the grid and markers. Each scene supports one camera, one sun and multiple point lights and spotlights. The camera keeps a level horizon. Clicking a model tests its imported triangles, so you can select another mesh through a gap. **F** frames the selected mesh using its actual bounds.

### Local lights

Choose **Add entity → PointLight** for light in every direction or **SpotLight** for a cone. Move the light and set **Color**, **Power** and **Range**. A positive range fades to zero at that distance and allows the renderer to skip the light in distant clusters. A range of zero has no cutoff. Existing point lights retain their original falloff.

Rotate a spotlight to aim its local negative Z axis. **Angle** is the outer half-angle in degrees. **Softness** sets the fraction of that angle used to fade the edge. At 30° and 0.25, full intensity extends to 22.5° and falls to zero at 30°. Both light types follow their parent. Only the sun casts shadows. Custom project surfaces can [read the same local light lists](../engine/renderer/README.md#clustered-forward-rendering) as the built-in surface.

## Work with scenes

In **Scenes** below the hierarchy, click **+ New** or press **⌘N**. Enter a name and choose **Blank** for an empty scene or **Starter** for the camera, sun, ground and spinning cube. **Copy current** (⇧⌘S) saves your current edits in a new scene and opens it. The original file stays untouched.

Click a scene name to open it. The blue row is the scene you edit, save and run with **Play**. Click the star beside any scene to make it the startup scene. The gold star tells you which saved scene the editor, standalone player and headless runner will open next time. This immediately updates `start_scene` in `project.toml` and leaves the open scene and its edits alone.

Press **Stop** before switching scenes. If the current scene has unsaved edits, choose **Save**, **Discard** or **Cancel**. Switching clears undo history. The editor remembers the camera view, selection and collapsed branches for each scene until you close the project.

The editor creates files in `scenes/` and also discovers `.scene` files in its subfolders. Only the open scene hot reloads. If you edit `start_scene` externally, reopen the project before changing it with the star.

## Assemble objects

Choose **Add entity → Empty**, name it `Rotor` and drag two meshes onto its hierarchy row. Add **Spin** to the rotor and press **Play**. The children turn together around its origin. Click the triangle next to a parent to collapse its branch.

The **Parent** menu beside **Transform** offers the same operation. The default **Keep world** setting recalculates local position, rotation and scale so the object stays in place. A rotated object under a nonuniformly scaled parent can require shear to keep its shape. If that happens the editor leaves it in place and explains why. Clear **Keep world** to reuse the local numbers under the new parent.

The inspector always shows local transforms. Move handles follow world axes and snap to half-unit coordinates by default. Rotation and scale handles adjust local values in 15° and 0.25 steps. Use the inspector for finer changes. Each drag or parent change makes one undo entry.

Duplicating or deleting a parent includes its descendants. Duplicating a branch containing a unique component such as the camera is disabled. To delete just the parent, move the children to the scene root first. Make structural edits outside Play.

## Saved files and hot reload

The project folder contains a small `project.toml` manifest, `scenes/main.scene`, `assets/` and `src/game.cpp`. The manifest uses three keys, one per line.

```toml
version = 1
name = "My Game"
start_scene = "scenes/main.scene"
```

The editor opens the start scene. Keep the final `end` line in the scene file. The loader uses that line to reject partial writes. Every entity has a numeric ID, a quoted name and a Transform. Omitted fields take their registered defaults. Saves rewrite the scene in a consistent order and replace the previous file atomically. Keep custom comments in a separate file.

Flat files keep the `scene 1` header. Saving a hierarchy writes `scene 2`. For example, `entity 12 "Blade" parent 7` makes entity 12 a child of entity 7. Parents can appear later in the file. Missing parents and cycles block a reload. Reparenting on disk during Play takes effect after Stop.

The editor checks the scene and assets about four times a second. A valid external edit to a clean scene clears undo history. If both copies changed, saving is blocked. Undo local changes to accept the disk version, or choose **Reload → Discard**. During Play, changed fields apply to the running world. Structural file edits such as new entities or components take effect on Stop.

Put glTF or GLB models and PNG or JPEG images under `assets/`. Cooked `.emodel` and `.etex` files also appear in the pickers. Select a **Mesh** and choose **Model**. Selecting a model sets **Materials** to **Imported**. Each primitive keeps its surface, and the entity's transform moves the imported hierarchy together. The hierarchy panel shows one project entity for the whole model. Use the [asset inspector](ASSETS.md) to examine individual nodes.

**Inspector** uses a single material for the merged geometry. This is the default for existing scene files without a `Materials` field. Switch back to Inspector to edit **Texture**, tint, roughness, metallic and emission. The editor and player both try the inspector surface if a material fails. Missing geometry falls back to the selected primitive and missing inspector textures use white. Hover the status warning for the full error.

## Edit a surface shader during Play

Create `shaders/scene.frag` beside your project's `assets/` and `scenes/` folders. This optional shader replaces the default opaque surface across the project. Use the existing [surface inputs and bindings](../engine/renderer/shaders/surface.glsl). For a starting point, copy the [built-in PBR shader](../engine/renderer/shaders/scene.frag) or try this unlit tint.

```glsl
#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "tint.glsl"

void main() {
    vec3 base = texture(albedo, texCoord).rgb * color.rgb;
    pixel = vec4(base * tint, 1.);
}
```

Save `const vec3 tint = vec3(1., .3, .3);` in `shaders/tint.glsl`. Press **Play** and change the tint to `vec3(.3, 1., .3)`. Replace `tint` in the fragment shader with an undefined name. The previous shader stays active. Hover over the status bar error for the full compiler output. Fix the name and save again. Reloading preserves the running world, camera and unsaved scene. Delete `shaders/scene.frag` to return to built-in shading.

The editor checks the source and nested literal includes about four times a second. Quoted includes resolve relative to their including file first. The editor passes the engine shader directory to `glslc` with `-I`. Use trusted projects. Opening a project can compile and run its shader. Compilation and the pipeline swap can briefly pause drawing. The compiled files live in a private temporary folder. The editor leaves the build's SPIR-V files untouched.

To check the saved startup scene, use `./build/editor "$game" --play-preview play.png` with a fresh output path. This captures the game camera without panels after 60 ticks, matching the player's `--preview` timing. The command fails if the project shader fails to compile or load. The regular editor stays open on shader errors.

## Add game code

Each project starts with an example in `src/game.cpp`. To use a project's C++ code, build the tools and player against that project explicitly.

```sh
cmake -S . -B build/my-game -DENGINE_GAME_PROJECT="$game" -DENGINE_BUILD_GRAPHICS=ON
cmake --build build/my-game --target editor player game_project --parallel 6
./build/my-game/editor "$game"
```

Select the cube, choose **Add component → Mover**, set **Speed** and save. Press **Play** and use the left and right arrow keys. The generated `register_game` function supplies the component, slider range and movement system. Change that file to define your own rules. Rebuild and reopen after C++ edits. Use the same build for every command that loads a scene containing custom components.

The [registration API](../engine/project/include/engine/project.h) supports floats, integers, choices, booleans, vectors, colors and asset paths. Systems run at 60 Hz. A system can spawn an object with `world.create(Pose{}, MeshRenderer{})`. The editor assigns a temporary ID, displays registered components and removes the row when the game destroys that object.

## Run outside the editor

```sh
./build/my-game/player "$game"
./build/my-game/game_project check "$game"
./build/my-game/game_project run "$game" 120
```

Pass `--live-probes` to the editor or player to enable [live indirect lighting](../engine/renderer/README.md#live-probes-in-applications) on supported Vulkan devices. Editor play previews and exported players use the same lighting. The preview flag warms the volume at a fixed simulation tick. With ray queries unavailable, both applications report the fallback and keep their standard lighting.

The player runs the saved startup scene in a window. Escape exits. The headless runner can also create a project with `game_project create DIR`. It builds with `-DENGINE_BUILD_GRAPHICS=OFF` on Linux and macOS. The player builds with `-DENGINE_BUILD_TOOLS=OFF`. For a screenshot, append `--preview path.png` to the editor or player command and choose a new filename.

To move a game outside the build tree, [export a macOS game](PACKAGING.md). Export compiles the saved project surface shader. An ordinary `player PROJECT` launch uses the built-in shader.

## Game-specific tools

Island, Impact and Siege retain their own tools and file formats. Island terrain editing is available through `./build/world`.

## Try the island

Use the [macOS graphics setup](../README.md#macos-graphics-build). The island works with Siege disabled.

```sh
cmake -S . -B build -DENGINE_BUILD_GRAPHICS=ON -DENGINE_BUILD_TOOLS=ON -DENGINE_BUILD_TERRAIN=ON -DBUILD_ISLAND=ON
cmake --build build --target world --parallel 8
./build/world
```

Drag **Sea level** to flood the island and watch the courier reroute or stop. Bring it back down, raise a ridge, then change **Seed**. The ridge stays where you painted it. Pick a timber patch, drag the gold center or an X/Z handle and adjust **Trees**. Quit and reopen the same world to see your edits.

| Control | Action |
| --- | --- |
| Left click | Select a site by its marker or bounds |
| Drag a selected site | Move across the surface. The X and Z handles constrain the movement |
| Start, Timber, Stone | Choose one, then click the ground to place it |
| Raise, Lower | Hold the left button to sculpt with the current brush radius. Select returns to picking |
| WASD, Q/E, Shift, right drag | Move, change height, move faster, look around |
| Space, F | Pause or resume the simulation, advance one tick and stay paused. Editing and camera movement remain available |
| C, Tab, Escape | Reset camera, hide or show tools, quit |

## Three tools

1. **Live inspector.** The [island tools](../apps/world/tools.cpp) edit site positions, radius and resource counts directly in the running world. Click a site to inspect or remove it. The first version handles starting spots, timber and stone. Each game chooses which objects and properties are editable.
2. **Debug overlays.** The [shared overlay](../engine/tools/include/engine/overlay.h) projects annotations into window coordinates. They stay visible through geometry. Each game supplies its own data.
3. **Terrain generation.** The [heightmap](../engine/terrain/terrain.cpp) samples five octaves of seeded noise on a 97 × 97 grid with half-meter spacing. Relief sets the height scale and frequency sets the size of features. Each erosion pass moves loose soil down steep slopes. Brush offsets apply last. Sea level moves the water and changes walkability. Picking uses the same triangle diagonal as rendering.

| Running game | Toggle | What it shows |
| --- | --- | --- |
| `world` | B | Site selection boxes |
| `world` | P | The courier's actual path from the first start to the closest reachable resource zone. The search uses four neighbors, avoids submerged cells and rejects steps above 0.6 m |
| `impact` | B | Oriented box edges and sphere outlines using the rigid bodies' current poses |
| [Live Siege](../README.md#live-battlefield) | H | The existing HUD plus pending inputs, corrections and replayed ticks over the tracked player. These client counters do not measure server dispatch p99 |

## World files

The default file is `island.world` in the working directory. Use `./build/world --world valley.world` for another map. The game saves when you release the mouse after an edit. **Save** writes on demand. A failed save is visible in the panel. A malformed file stops loading before edits can replace it.

[The versioned file](../games/island/storage/storage.cpp) stores generator settings, water level, sites with IDs and sparse height offsets. It excludes camera position, UI state and the courier's progress. The same reader works without graphics. To capture an existing map without saving changes, run `./build/world --world valley.world --preview build/valley.png`. Omitting `--world` during a preview uses the built-in island. Previews ignore live input and sample tick 75.

## Integration and checks

[Dear ImGui](../third_party/README.md) and the Vulkan backend are confined to tools-enabled graphics targets. Create an overlay after opening the engine. Between polling and rendering, call `Overlay::begin`, draw the game's controls and annotations, then call `Overlay::end`. The renderer composites them after tone mapping. Generated terrain replaces one mesh handle on each change. The current uploader waits for the GPU during replacement.

`terrain_test` checks generation, erosion and picking. `island_test` checks editing, pathfinding and movement. `island_storage_test` checks save integrity. All three run without a window. On a Mac, `tools_test` drives selection, a constrained drag, regeneration, sculpting, placement and reloading. `world_preview` captures the scene. With `-DENGINE_BUILD_TOOLS=OFF`, the island still runs and loads maps. Editing, overlays and autosave are disabled. See [Engine architecture](ARCHITECTURE.md) for ownership and build options.
