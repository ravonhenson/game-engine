# Vendored sources

The engine builds from these source copies offline. No package manager, nested Git checkout or configure-time download is required. Preserve the upstream notices when redistributing builds.

| Library | Upstream revision | Contents | License |
| --- | --- | --- | --- |
| [Dear ImGui 1.92.5](https://github.com/ocornut/imgui/releases/tag/v1.92.5) | `6d910d5487d11ca567b61c7824b0c78c569d62f0` | Core, widgets, tables, drawing and Vulkan backend | [MIT](imgui/LICENSE.txt) |
| [ozz-animation 0.17.0](https://github.com/guillaumeblanc/ozz-animation/releases/tag/0.17.0) | `744eb9d99f606eda849acb0b1204f7a3dc20bca1` | CPU skeleton and clip runtime, base library and selected offline builders | [MIT](ozz/LICENSE.md) |
| [Jolt Physics 5.7.0](https://github.com/jrouwe/JoltPhysics/releases/tag/v5.7.0) | `cf16769bb0ede9c45d57d06068ff0689e9702f5c` | `Jolt/` including the upstream library source list | [MIT](jolt/LICENSE) |
| [cgltf 1.15](https://github.com/jkuhlmann/cgltf/releases/tag/v1.15) | v1.15 | glTF parser | [MIT in header](cgltf.h) |

[CMakeLists.txt](CMakeLists.txt) builds the animation and physics libraries as private dependencies. Both can be disabled independently with `ENGINE_BUILD_ANIMATION` and `ENGINE_BUILD_PHYSICS`. Jolt uses its own source list without importing its top-level build settings. The engine exposes its own math and runtime types. The sandbox and server can choose different sets of modules.

## Updating

For Dear ImGui copy the four core translation units, their headers, the bundled `imstb_*` headers, `imconfig.h`, `backends/imgui_impl_vulkan.{h,cpp}` and `LICENSE.txt`. Only graphics builds with in-game tools enabled need these sources. Run `tools_test` and `world_preview` on a Mac with Vulkan.

1. Check out the upstream tag in a temporary directory and record its commit here. Compare the existing files against that revision using paths relative to `ozz/` or `jolt/`.
2. For Jolt copy the tracked `Jolt/` directory and `LICENSE`. For ozz copy `LICENSE.md`, `AUTHORS.md`, the headers and source files under `base` and `animation/runtime` in `include/ozz/` and `src/`. Under `animation/offline` include the export headers and the headers and sources for `animation_builder`, `skeleton_builder`, `raw_animation`, `raw_animation_utils` and `raw_skeleton`. Check for new dependencies and removed files. Keep upstream files unmodified.
3. Run the [standalone and desktop checks](../README.md) and the headless playback tests with both options off. Check infantry joint order, clip endpoints, contact behavior and stale body handles. Recheck licenses and build settings before shipping.
