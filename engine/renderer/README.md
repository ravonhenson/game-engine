# Renderer

The [renderer](include/engine/engine.h) provides PBR, a shadow pass and a fullscreen tone mapper. An application can replace the fragment shader for opaque surfaces, the fullscreen pass, or both. The engine still owns vertex inputs, depth testing, textures, the HDR target and presentation.

## Frame lifecycle

Applications can prepare [scene data](../scene/include/engine/scene.h) without linking Vulkan or opening a window. [Engine](engine.cpp) validates draw inputs and owns the window. The [frame loop](vulkan/vk_renderer.cpp) coordinates the following parts.

| Module | Responsibility |
| --- | --- |
| [Context](vulkan/context.cpp) | Instance, surface, device, queue and command pool |
| [Swapchain](vulkan/swapchain.cpp) | Images, views, fence, semaphores, acquire, submit and present |
| [Pipelines](vulkan/pipelines.cpp) | Shader programs and graphics pipelines for the target format |
| [Passes](vulkan/passes.cpp) | Record culling, shadows, scene, resolve and readback commands |
| [FrameProfiler](vulkan/profiler.cpp) | Timestamp queries and delayed counts for submitted frames |

`Engine::render` returns false on failure. Once an image is acquired, an interrupted frame leaves the swapchain marked for replacement. A retry rebuilds it and its synchronization objects before waiting on a fence. This covers a rejected submission after the fence was reset. Only successful submissions advance the profiler. A lost device or surface makes subsequent draws fail immediately. Destroy the engine and open a new one to recover from either loss.

## Directional shadows

The default is a single 2048² depth map centered on the world. Setting `Lighting::cascaded_shadows` reuses that allocation for three 1024² tiles. Two camera-relative tiles cover the foreground. The third covers the original world extent at lower resolution. `shadows = false` disables all three.

The [shadow pass](vulkan/passes.cpp) clears the atlas once and repeats the caster draws with a different viewport, scissor and split index. The [projection](shaders/frame.glsl) snaps the camera-relative centers to light-space texels. The [receiver](shaders/surface.glsl) blends across depth boundaries and clamps the 3×3 filter to the current tile. The tradeoff is more geometry work and coarser distant shadows in exchange for finer detail near the camera. [Cinder Gate](../../research/PLAYABLE.md) compares the two paths.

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
| `EffectProgram::surface` | Path to a fragment shader using [surface.glsl](shaders/surface.glsl). Write linear color to `pixel.rgb` and 1 to alpha for the default tone mapper. The cleared background has zero alpha. |
| `EffectProgram::resolve` | Path to a fullscreen fragment shader using [resolve.glsl](shaders/resolve.glsl). Read `hdr` and output linear display color. The swapchain converts to sRGB. The helper exposes `toneMap` and `skyDirection`. |
| `Lighting::effect` | Selects the frame's default surface and its single fullscreen pass. An empty shader path inherits the corresponding stage from slot zero. |
| `Material::effect` | Overrides just that draw's surface. Reset the optional to inherit the frame selection. Draw order is preserved. |
| `Material::parameters` | Three floats, exposed to the surface shader as `materialParams`. |
| `Lighting::parameters` | Eight four-float vectors, shared by all draws and the fullscreen pass as `effectParams[0..7]`. The remaining lighting inputs are in [frame.glsl](shaders/frame.glsl). |

For non-color data, set `EffectProgram::packed` to true and supply both stages. The [Breakers surface](../../apps/sandbox/shaders/zine.frag) stores tone, ink, layer and signed depth for its [matching fullscreen pass](../../apps/sandbox/shaders/zine_resolve.frag). The engine rejects per-draw overrides in a packed frame and rejects packed effects on individual materials.

Use trusted SPIR-V built for these interfaces. Pipelines are created at startup and reused across ordinary resizes and `release_assets()`. Keep the compiled files available for display format changes. The API supports opaque materials and one fullscreen pass per frame.

Call `Engine::reload_surface(path)` between frames to replace the default surface with a compiled fragment shader. Use a fresh path for each candidate and retain the active file until replacement succeeds. A failed load or pipeline creation returns false and leaves the previous pipeline in use. Pass an empty path to restore the built-in surface. The renderer waits for submitted work before retiring the old pipeline. The [editor](../../docs/EDITOR.md#edit-a-surface-shader-during-play) handles file watching and GLSL compilation.

## Instanced draws

Pass an optional `InstanceScene` as the last argument to `Engine::render`. The spans must stay valid through the call. See the [battlefield viewer](../../apps/battlefield/main.cpp) for an example.

- Group compatible materials and meshes into `InstanceModel` entries. Each has a near and far draw, a sphere centered at `(0, center_y, 0)` and a distance at which the far mesh takes over. Size the sphere to contain both meshes through every pose, including draw-local transforms.
- Each `Instance` supplies position, yaw, positive uniform scale and indices into the model and pose tables. Keep the instance array intact. The renderer builds separate index lists per model and detail level. The shadow pass uses the far mesh for every caster, including off-camera objects. Set `Lighting::shadow_extent` to the desired half-width in world units.
- For [skeletal animation](../../docs/ANIMATION.md), supply a flat array of skinning matrices ordered by pose then mesh joint. Set `joints` to the imported palette size. Both vertex passes blend up to four normalized influences from `JOINTS_0` and `WEIGHTS_0`. The renderer checks all active indices on both LOD meshes before submission. Leave `joints` at zero and the matrix span empty to display the original geometry.
- `Submission::Instanced` runs frustum and distance tests on the CPU. `Individual` issues one draw per surviving object and `Indirect` submits CPU-built indirect arguments. `GpuCull` compacts indices and fills indirect counts in a compute pass. `GpuOcclusion` also tests the supplied opaque XY rectangles. Each rectangle must lie entirely inside actual opaque geometry. The renderer only rejects bounds fully behind its silhouette.
- Enable profiling before drawing. After the next submission, `stats().frame.previous_instances` reports the preceding frame's supplied, visible and near counts, draw calls and device buffer bytes. The GPU timestamp pair has the same delay. The draw count includes scene, shadows, resolve and any indirect calls whose instance count is zero.

## Verification

The [independent test](../../tests/effects.mm) uses a [flat material](../../tests/shaders/flat.frag) and a [channel swap](../../tests/shaders/swap.frag). It checks rendered pixels, invalid IDs, missing shader files and scene release. The [recovery test](../../tests/frame_recovery.mm) injects rejected submissions and device loss after acquiring real images. The tests require a macOS desktop with Vulkan available.

```sh
cmake --build build -j
ctest --test-dir build -L desktop --output-on-failure
```

During milestone 4.5, six PBR captures matched their pre-change PNGs byte for byte on the Apple M5. Across three toon and twelve Breakers captures, the largest channel difference was 1 out of 255. At most 2,191 of 2,073,600 pixels changed in a frame. The [renderer smoke test](../../tests/render_smoke.mm) also switches between styles and checks that two resizes leave the pipeline creation count unchanged.
