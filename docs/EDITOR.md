# In-game tools

The editor lives inside the running game. Its scope is a live inspector, world-space debug overlays and terrain generation controls. Asset browsing, drag-and-drop scene building and visual scripting are out of scope.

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
