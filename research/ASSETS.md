# Shared rendering assets

Each open [Engine](../engine/renderer/include/engine/engine.h) owns a [cache](../engine/renderer/vulkan/asset_cache.cpp). A draw borrows mesh and texture handles. Copying a draw or editing its transform and material leaves the cached model and other copies unchanged.

```cpp
engine::Engine app;
if (!app.open(960, 540, "Courtyard", {}, "assets")) return 1;
auto guard = app.load_model("windward/guard.gltf");
if (guard.empty()) return 1;
auto second = guard;
for (auto& part : second) part.position.x += 2;
// Render both groups until the scene ends.
if (!app.release_assets()) return 1;
```

## Source identity and CPU ownership

The [catalog](../engine/assets/include/assets/library.h) resolves source names relative to a content root. Use `windward/guard.gltf` as the persistent ID. Moving the root preserves that ID. Renaming a file requires updating its references. Aliases that resolve to the same canonical path share an ID. The root applies to imported content. Shader filenames still come from the build. Omitting the root from `Engine::open` preserves native path loading.

Headless tools and simulations can own a separate CPU library. A model retains primitive boundaries and includes root-relative material image names. A mesh contains merged geometry. Each representation is cached independently.

```cpp
assets::Library library("assets");
auto mesh = library.mesh("battlefield/footman.gltf");
if (!mesh) return 1;
library.clear();
// The reader still owns the immutable geometry.
auto vertex_count = mesh->vertices.size();
```

Clearing the CPU library releases its references. The last reader frees each retained import. The renderer shares the catalog rules and uploads directly from temporary import data. GPU release and CPU cache clearing operate independently. Both paths assume trusted project assets. The catalog resolves top-level files and material images, while cgltf reads referenced geometry buffers.

## GPU lifetime

Load on the rendering thread. `release_assets()` waits for the graphics queue and frees **all** imported meshes, images and descriptor sets for this engine. The window, render targets, lighting environment and fallback white image survive. Destroying the engine also frees its assets. Call release between scenes or to reload changed files. Individual assets stay resident even when the last draw using them goes out of scope.

Handles include a slot and a generation. Rendering rejects an old handle even when the same slot has been reused. A handle from another engine is also invalid. Keep these handles out of saved games and simulation state.

## Sharing rules

- Canonical file paths identify meshes and models. A single primitive uses the same geometry via `load_model` and `load_mesh`. For multiple primitives, `load_mesh` creates a separate merged mesh.
- Each image is uploaded once per canonical path and GPU format. A base color uses sRGB. Normal, metallic-roughness and occlusion maps use linear data. The last two can share a packed image.
- A texture set binds those four images in order. Missing maps use the built-in white image. Color factors and other per-draw parameters consume no extra sets. The current pool holds 128 unique sets.
- A failed import rolls back its own uploads and bindings. Earlier assets remain usable. `app.stats().assets` reports resident meshes, imported images and texture sets.

## Breakers allocation check

Run the [asset test](../tests/asset_cache.mm) on a macOS desktop with Vulkan available.

```sh
cmake -S . -B build/release -DENGINE_BUILD_GRAPHICS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --target asset_cache_test -j
ctest --test-dir build/release -R '^asset_cache_test$' -V
```

The test loads the seven Breakers source models twice in the same engine. Their 72 primitives use vertex and index buffers and share one all-white texture set. Counts below cover explicit Vulkan device memory allocations above the empty renderer baseline on the Apple M5 with MoltenVK 1.4.2. Total allocations include staging buffers.

| Measurement | Before caching | With caching |
| --- | ---: | ---: |
| First load, total allocations | 432 | 288 |
| First load, live allocations | 216 | 144 |
| First load, live bytes | 6,956,160 | 6,946,944 |
| Second load, additional allocations | 360 | 0 |
| Second load, primitives loaded | 56 of 72 | 72 of 72 |

The old second load exhausted the descriptor pool. The main savings came from eliminating duplicate bindings and uploads. The small reduction in live bytes reflects the size of the 1×1 white images. Breakers and Windward preview PNGs matched their pre-change captures byte for byte.
