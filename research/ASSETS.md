# Shared rendering assets

Each open [Engine](../engine/renderer/include/engine/engine.h) owns a [cache](../engine/renderer/vulkan/asset_cache.cpp). A draw borrows mesh and texture handles. Copying a draw or editing its transform and material leaves the cached model and other copies unchanged.

```cpp
engine::Engine app;
if (!app.open(960, 540, "Courtyard", {}, "assets")) return 1;
auto guard = app.load_model("windward/guard.gltf");
if (guard.empty()) return 1;
auto second = guard;
const auto parent = engine::model_matrix({2, 0, 0}, {1, 1, 1}, 0);
for (auto& part : second)
    part.world_matrix = engine::affine::compose(parent, part.matrix());
// Render both groups until the scene ends.
if (!app.release_assets()) return 1;
```

## Source identity and CPU ownership

The [catalog](../engine/assets/include/assets/library.h) resolves source names relative to a content root. Use `windward/guard.gltf` as the persistent ID. Moving the root preserves that ID. Renaming a file requires updating its references. Aliases that resolve to the same canonical path share an ID. The root applies to imported content. Shader filenames still come from the build. Omitting the root from `Engine::open` preserves native path loading.

Headless tools and simulations can own a separate CPU library. A model retains the active hierarchy and each unique primitive. Each map has a root-relative path in `Primitive::maps`, encoded image data in `Primitive::embedded`, a prefiltered image in `Primitive::prepared`, or no source. Repeated uses share immutable data. `Library::model` checks dependencies. `asset_tool inspect` also decodes the images. A mesh contains merged geometry. Each representation is cached independently.

```cpp
assets::Library library("assets");
auto mesh = library.mesh("battlefield/footman.gltf");
if (!mesh) return 1;
library.clear();
// The reader still owns the immutable geometry.
auto vertex_count = mesh->vertices.size();
```

Clearing the CPU library releases its references. The last reader frees each retained import. The renderer retains data for pending copies until submission. GPU release and CPU cache clearing operate independently. Both paths assume trusted project assets. Rooted imports check top-level files, material images and external geometry buffers against the same catalog.

## GPU lifetime

Load on the rendering thread. `release_assets()` waits for the graphics queue and frees **all** imported meshes, images and descriptor sets for this engine. The window, render targets, lighting environment and fallback white image survive. Destroying the engine also frees its assets. Call release between scenes or to reload changed files. Individual assets stay resident even when the last draw using them goes out of scope.

Handles include a slot and a generation. Rendering rejects an old handle even when the same slot has been reused. A handle from another engine is also invalid. Keep these handles out of saved games and simulation state.

## Sharing rules

- Canonical paths identify meshes and models. A single primitive drawn once at identity shares geometry between `load_model` and `load_mesh`. Otherwise `load_mesh` creates a separate merged mesh. Repeated nodes in `load_model` share the same GPU primitive.
- External images are cached by canonical path and usage. Embedded and cooked images use the owning model ID, image index and usage. Base color and emission share sRGB data. Normals use a dedicated vector-filtered chain. Metallic-roughness and occlusion can share a packed linear image.
- A texture set binds base color, normal, metallic-roughness, occlusion and emission in that order. Missing maps use the built-in white image. Factors consume no extra sets. Pools hold 128 unique sets apiece and the renderer allocates more on demand. The [ORCA Bistro exterior](../docs/RENDER_BENCHMARKS.md) exercises this with 132 distinct bindings.
- A failed import rolls back its own uploads and bindings. Earlier assets remain usable. `app.stats().assets` reports resident meshes, imported images and texture sets.

## Windows upload and texture checks

On an RTX 4070 SUPER, `cooked_model_test` measured 1,053,696 bytes of imported texture allocations for the Gatehouse source and 486,912 bytes for the BC1, BC5 and RGBA8 chains. This is a 53.8% reduction for this model and device. Both used 27 mip levels across three images. The 960 × 600 lossless capture matched every source pixel. The compressed capture had a mean absolute RGB difference of 1.002 per channel on a 0–255 scale. Seven meshes and three images transferred in one batch. The next frame submitted no extra transfers.

The Windows Breakers check allocated 72 mesh buffers on first load and zero additional buffers on a repeat load. Each primitive now uses one combined vertex and index buffer. This count is taken before frame staging. The earlier measurements below used separate buffers and synchronous copies.

## Historical Breakers allocation check

Run the [asset test](../tests/asset_cache.mm) on a Windows or macOS desktop with Vulkan available.

```sh
cmake -S . -B build/release -DENGINE_BUILD_GRAPHICS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --target asset_cache_test -j
ctest --test-dir build/release -R '^asset_cache_test$' -V
```

The test loads seven Breakers source models twice in one engine. The following measurements used the earlier upload path on an Apple M5 with MoltenVK 1.4.2. Counts cover explicit device allocations above the empty renderer baseline, including staging buffers.

| Measurement | Before caching | With caching |
| --- | ---: | ---: |
| First load, total allocations | 432 | 288 |
| First load, live allocations | 216 | 144 |
| First load, live bytes | 6,956,160 | 6,946,944 |
| Second load, additional allocations | 360 | 0 |
| Second load, primitives loaded | 56 of 72 | 72 of 72 |

The old second load exhausted the descriptor pool. The main savings came from eliminating duplicate bindings and uploads. The small reduction in live bytes reflects the size of the 1×1 white images. Breakers and Windward preview PNGs matched their pre-change captures byte for byte.
