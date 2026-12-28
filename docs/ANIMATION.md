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
| Tab | Ease into idle, then alternate between walking and idling |
| Space, F | Pause or resume, advance one tick and stay paused |
| B | Toggle the original bind geometry. Pause first to compare the same instant |
| R, C | Restart the automatic speed sweep, reset the camera |
| WASD, Q/E, drag | Fly, change height, look around |
| T, O | Switch toon and PBR shading, toggle outlines |
| Escape | Quit |

The [preview](../apps/sandbox/animation_preview.cpp) varies speed smoothly from 0 to 1.5 m/s and back over five seconds. The soldiers stay in place and play a third of a second apart. The capture samples tick 75 at 60 Hz, halfway between idle and walk. Tab takes over the speed until you press R. While paused, press F to advance the transition.

[Battlefield](../apps/battlefield/playback.cpp) still samples 32 phases of each clip once at startup and shares the resulting 64 poses across all players. With animation or CPU asset import disabled, playback builds a procedural table with the same dimensions. The server and replay format are unchanged.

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

## Blend locomotion

Create a sampler once and feed it the horizontal velocity resolved by collision each tick. When a wall stops the character, zero speed selects the animated idle pose even if forward is still held. The sampler writes only the skinning palette. Physics owns the character's position.

```cpp
engine::animation::LocomotionSampler motion(rig.clip("idle"), rig.clip("walk"), 1.5f);
std::vector<engine::Mat4> pose(rig.skeleton.palette_size());
auto update_pose = [&](engine::Vec3 velocity, double elapsed_seconds) {
    motion.sample(std::hypot(velocity.x, velocity.z), elapsed_seconds, pose);
};
```

Speed is in meters per second. Pass total elapsed seconds since playback began. Each clip loops at its authored duration, so use matching cycle lengths and footfall timing for synchronized strides. Sampling the same speed and time reproduces the same pose, including after a seek.

The sampler linearly weights adjacent clips by speed. At 0.75 m/s in this example, idle and walk contribute equally. Speeds at or above 1.5 m/s give full walk. For a rig with a run clip, append `, rig.clip("run"), 4.f` to the constructor to blend from walk to full run at 4 m/s. The infantry rig has only idle and walk. The sampler blends local translations, scales and quaternion rotations before evaluating the hierarchy and applying inverse binds.

All clips must share the same skeleton. Specify positive, increasing speed thresholds. Speed and time must be finite and nonnegative. Invalid inputs or an incorrectly sized palette throw `std::invalid_argument`.

## Export settings

- Use a local glTF or GLB. The mesh reader loads the first mesh's triangle primitives with positions, normals and UV0. Use one skin for that mesh. Keep the mesh in bind space.
- Export one `JOINTS_0` and `WEIGHTS_0` pair per primitive. Use four unsigned byte or unsigned short indices. Weights can be floats or normalized unsigned bytes or shorts. The importer normalizes each nonzero sum, clears unused indices and rejects extra influence sets. Use at most four influences per vertex.
- Export inverse binds as float MAT4 values in skin order. Omitted glTF inverse binds default to identity. For skeletons authored directly in C++, omitting the skin bindings derives them from the local rest transforms.
- Use positive scale, translation and quaternion rotation tracks with **LINEAR** interpolation. The channels can have different key times. Static ancestors may use a matrix that decomposes into these transforms. Bake stepped or cubic curves into linear keys before exporting. Morph targets are outside this path.
- The [infantry generator](../tools/battlefield.py) writes the joint layout and inverse binds for every role and LOD. The detailed footman carries the shared `walk` and `idle` clips. Cloth and sleeves blend between nearby joints. The weapons stay rigid.

## Verification

`animation_test` uses synthetic idle, walk and run clips to check local transforms, speed thresholds, looping and repeated sampling. `rig_test` checks the infantry's idle and walk endpoints and the blended thigh rotation about the hip. Both run without a display.

```sh
ctest --test-dir build -R '^(animation|rig|infantry|skinning|instance)_test$|^infantry_preview$' --output-on-failure
```

The CPU tests check palette order, helper nodes, independent channel times, missing bind matrices, malformed input and animated culling bounds. The [Vulkan test](../tests/skinning.mm) uses a four-weight triangle. Moving its fourth joint by 1.25 m with a weight of 0.4 must move the triangle and its shadow by 0.5 m. The exact matrix blend must match a translated reference pixel for pixel. A separate comparison allows for ozz quaternion compression in the imported clip.
