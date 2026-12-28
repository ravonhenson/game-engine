# Skeletal animation

## Inspect a clip

Use the [macOS graphics build](../README.md#macos-graphics-build) with animation enabled. The preview uses the courtyard and three infantry models. It runs independently of the Siege server and the editor.

```sh
cmake --build build --target animation_preview
./build/animation_preview
./build/animation_preview --preview build/infantry.png
```

| Input | Action |
| --- | --- |
| Tab | Switch between walk and idle |
| Space, F | Pause or resume, advance one tick and stay paused |
| B | Toggle the original bind geometry. Pause first to compare the same instant |
| R, C | Restart playback, reset the camera |
| WASD, Q/E, drag | Fly, change height, look around |
| T, O | Switch toon and PBR shading, toggle outlines |
| Escape | Quit |

The scripted capture samples tick 15. The [preview](../apps/sandbox/animation_preview.cpp) samples three phases directly. [Battlefield](../apps/battlefield/playback.cpp) samples 32 phases of each clip once at startup and shares the resulting 64 poses across all players. With animation or CPU asset import disabled, playback builds a procedural table with the same dimensions. The server and replay format are unchanged.

## Import and sample

Link the optional `engine_gltf_animation` target. It depends on the CPU asset and animation libraries. The [importer](../engine/assets/animation/import.cpp) reads the skin associated with the first mesh in the file and compiles its joint channels into ozz clips. The returned skeleton and clips own their data after the file closes.

```cpp
#include "assets/animation.h"

assets::Catalog catalog("assets");
auto rig = assets::load_rig(catalog, "battlefield/footman.gltf");
const auto& clip = rig.clip("walk");
engine::animation::Sampler player(clip);
std::vector<engine::Mat4> pose(clip.palette_size());
player.sample(clip.duration() * .25f, pose);
```

Keep one sampler per independent playhead. Times clamp to the clip endpoints. The application chooses when to loop. A missing name or unsupported rig throws `std::invalid_argument`. Unnamed clips remain available by index in `rig.clips`.

A hierarchy can include helper nodes with no vertex weights. `joint_count()` counts every evaluated node. `palette_size()` counts the entries in `skin.joints`. Each output matrix multiplies the sampled joint's accumulated transform by its inverse bind matrix. The output order matches the mesh's joint indices regardless of node order or ozz's internal traversal.

To draw, load the same mesh, set `InstanceScene::joints` to the palette size and provide the matrices in `InstanceScene::poses`. Concatenate complete palettes for additional poses. `Instance::pose` selects one palette. The [shared vertex shader code](../engine/renderer/shaders/instances.glsl) blends matrices before applying the instance transform in both geometry passes. Supply bounds large enough for every pose used by each LOD.

## Export settings

- Use a local glTF or GLB. The mesh reader loads the first mesh's triangle primitives with positions, normals and UV0. Use one skin for that mesh. Keep the mesh in bind space.
- Export one `JOINTS_0` and `WEIGHTS_0` pair per primitive. Use four unsigned byte or unsigned short indices. Weights can be floats or normalized unsigned bytes or shorts. The importer normalizes each nonzero sum, clears unused indices and rejects extra influence sets. Use at most four influences per vertex.
- Export inverse binds as float MAT4 values in skin order. Omitted glTF inverse binds default to identity. For skeletons authored directly in C++, omitting the skin bindings derives them from the local rest transforms.
- Use positive scale, translation and quaternion rotation tracks with **LINEAR** interpolation. The channels can have different key times. Static ancestors may use a matrix that decomposes into these transforms. Bake stepped or cubic curves into linear keys before exporting. Morph targets and animation blending between clips are outside this path.
- The [infantry generator](../tools/battlefield.py) writes the joint layout and inverse binds for every role and LOD. The detailed footman carries the shared `walk` and `idle` clips. Cloth and sleeves blend between nearby joints. The weapons stay rigid.

## Verification

```sh
ctest --test-dir build -R '^(animation|rig|infantry|skinning|instance)_test$|^infantry_preview$' --output-on-failure
```

The CPU tests check palette order, helper nodes, independent channel times, missing bind matrices, malformed input and animated culling bounds. The [Vulkan test](../tests/skinning.mm) uses a four-weight triangle. Moving its fourth joint by 1.25 m with a weight of 0.4 must move the triangle and its shadow by 0.5 m. The exact matrix blend must match a translated reference pixel for pixel. A separate comparison allows for ozz quaternion compression in the imported clip.
