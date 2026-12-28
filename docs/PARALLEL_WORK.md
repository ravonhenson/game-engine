# Parallel work on the editor and characters

Start each assignment from the same revision with the scene editor changes in `98b52d5`. Use one Git worktree, build directory and scratch project per agent. Each branch should build and pass its own tests before any other branch lands.

| Branch | Deliverable | Files this agent edits |
| --- | --- | --- |
| `editor/shader-reload` | Live shader edits and compiler diagnostics | `apps/editor/`, `engine/renderer/` except `vulkan/shader.h`, `tests/editor.cpp`, `tests/effects.mm`, `docs/EDITOR.md` |
| `player/package` | A relocatable macOS game | `apps/project/player.cpp`, `apps/project/CMakeLists.txt`, `engine/renderer/vulkan/shader.h`, new packaging scripts and tests under `tools/package/`, `docs/PACKAGING.md` |
| `physics/character` | Fixed-step movement and collision | `engine/physics/`, `tests/physics.cpp`, `docs/CHARACTER.md` |
| `animation/locomotion` | Speed-driven skeletal blending | `engine/animation/`, `apps/sandbox/animation_preview.cpp`, `tests/animation.cpp`, `tests/rig.cpp`, `docs/ANIMATION.md` |

Use the existing targets for the first pass. One integrator owns the root, engine and test CMake lists, shared project schema, roadmap and CI. If a new source needs registration in those lists, coordinate that edit with the integrator. Run desktop tests one worktree at a time on a shared Mac. Headless tests can run independently.

## Shader reload

Let an author put an optional `shaders/scene.frag` in their game project using the existing [surface interface](../engine/renderer/shaders/surface.glsl). Watch the source and includes. Compile with `glslc` into a private temporary directory and use the existing `Shader::loadFile` path. Preserve the built-in filenames, shader interfaces and build outputs.

Run `editor_test` and `effect_test`. Prove a valid edit changes the image during Play, a broken edit shows a useful diagnostic and retains the previous image, and fixing it resumes updates. Keep the running world, camera and unsaved scene intact.

## Standalone packaging

Export a project-specific player, manifest, scenes, assets and compiled shaders. Keep ordinary `player PROJECT` launches working. Own packaged resource lookup in [shader.h](../engine/renderer/vulkan/shader.h). Keep both `Shader::load` and `Shader::loadFile` callable as they are today.

Use the current built-in SPIR-V names. When the optional project shader exists, compile it at export as `scene.frag.spv` in the package only. Test with an independently authored shader fixture. Export must work without running the editor or reading its cache.

Move the package, launch from an unrelated working directory with the original project and build outputs unavailable, and verify the starred scene, a textured mesh and the shader. Test a missing packaged shader too. Report any machine-installed runtime dependencies.

## Character controller

Use the existing Jolt world and fixed timestep. Accept desired horizontal velocity in meters per second. Return position, resolved velocity and grounded state. Use synthetic ground, ramps, steps and walls in `physics_test`. Keep Jolt types private and keep the library usable with graphics, animation and terrain disabled.

Verify the character rests on the ground, climbs a legal step and slope, rejects an excessive rise and stops at a wall. Replay identical inputs at the same tick rate and compare the trajectory. Run `impact_test` for rigid-body regressions.

## Locomotion blending

Blend local joint transforms before computing skinning matrices. Take actual horizontal speed in meters per second and elapsed time as inputs. Use a scripted speed sweep while the controller is in development. Animation must leave simulation position and collision untouched.

The existing infantry rig has idle and walk clips. Use a synthetic third clip to exercise run blending in `animation_test` and show smooth idle-to-walk transitions in `animation_preview`. Check endpoint poses, continuity through thresholds, repeated sampling and zero speed. Run `rig_test` and `infantry_preview` too.

## Integration

Play and export share the [same compiler invocation](../apps/project/surface_compiler.cpp). The [combined character test](../tests/character_motion.cpp) builds whenever physics and glTF animation are enabled. Run both checks after bringing the changes together.

1. Edit a project shader, save the scene and [export](PACKAGING.md). Compare the image from `editor PROJECT --play-preview play.png` with the moved game's `player --preview game.png`. Both commands capture the game camera at tick 60.
2. Run `ctest --test-dir build -R '^character_motion_test$' --output-on-failure`. Walking into a wall should bring the pose back to idle even with forward held. Sliding along the wall should restore the walking pose.

Then connect authored spawn points, edited terrain, a production run clip and the third-person camera. Keep those items open on the [roadmap](../ROADMAP.md#11-character-systems) until the playable character passes the full exit check.
