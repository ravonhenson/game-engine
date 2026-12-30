# Asset pipeline

## Inspect a model

Run these commands from the repository root after a Windows graphics build with tools enabled. The sample uses the existing Gatehouse and Zine models. Both output folders must be new when generating the sample and exporting it.

```powershell
python -B .\tools\asset_sample.py .\build\win\asset-sample
.\build\win\package_game.exe --cook .\build\win\asset-sample .\build\win\asset-release
```

Open the comparison as often as needed.

```powershell
.\build\win\asset_viewer.exe .\build\win\asset-sample\assets\armory.gltf --compare .\build\win\asset-release\assets\cooked\1.emodel --focus 5
```

- Press **Tab** to switch between the source and cooked version at the same camera angle. Drag to orbit, right-drag to pan, scroll to zoom and press **F** to reset.
- Select **Center armor** and turn on **Isolate selected node**. Its helmet, plume, shield and axe stay attached. Selecting the helmet also keeps the plume. **Show all** returns to the entire model.
- Toggle **Neutral material** to see the same geometry with a uniform surface. The draw and triangle counts follow the visible nodes. Texture figures cover the entire active version, even when a node is isolated. Comparison loads both versions into memory.
- The sample has six mesh definitions, 15 scene nodes, 33 unique primitives and 75 draws. The gate, armor and equipment all come from one glTF. The cooked package uses one self-contained `.emodel`.

For another model, run `asset_viewer FILE`. Use `--node INDEX` to isolate a subtree, `--focus INDEX` to frame it in context, or `--preview NEW.png` to save a capture. The optional `--compare FILE.emodel` expects the same draw ordering and transforms.

```powershell
.\build\win\editor.exe .\build\win\asset-sample
.\build\win\asset-release\player.exe
```

In the editor, select **Armory** and switch **Mesh → Materials** between **Imported** and **Inspector**. Press **Play** to view the saved camera. See [editor workflow](EDITOR.md) and [export](PACKAGING.md).

## Inspect and cook without a window

The `asset_tool` target is available with `engine_assets` on Windows and macOS, including graphics-off builds. It uses native image decoders. `engine_assets` can read cooked data without these decoders.

```powershell
.\build\win\asset_tool.exe inspect .\assets\gatehouse\gate.gltf
.\build\win\asset_tool.exe cook .\assets\gatehouse\gate.gltf .\build\win\gate.emodel
.\build\win\asset_tool.exe cook .\assets\tile.png .\build\win\tile.etex
.\build\win\asset_tool.exe inspect .\build\win\gate.emodel
```

`inspect` reads the complete model and verifies its image dependencies. It lists nodes, parent indices, positions, primitive ranges, materials, image sizes, mip counts, encodings and total texture payload. Elapsed time includes parsing and reporting. A nonzero exit reports a failure. Use `--rgba` when cooking to keep uncompressed texels. Use `--geometry` for a model that will always use an inspector material. This skips material images.

The [cooker](../engine/assets/cook.cpp) prepares data once per image and usage. Version 4 `.emodel` files contain the parent-first node hierarchy, local transforms, perspective cameras, point and directional lights, spotlights with inner and outer cone angles, vertex and index data, material factors, alpha settings and deduplicated image mip chains. `.etex` stores one complete texture. The reader checks the file signature, version, layout, ranges and references. It accepts version 3 without spotlights and version 2 with opaque materials and no camera or light metadata. Rebuild older players before packaging version 4 assets. Both `.emodel` and `.etex` use this version. A successful write replaces a previous cooked file via a temporary file in the same directory.

Cooking trades extra disk space in some cases for ready-to-upload data. GPU block compression can still occupy more disk space than PNG or JPEG. The runtime can open a cooked file with all its source files absent.

## Engine contracts

- `assets::Catalog` resolves names relative to a root. A rooted import checks external geometry buffers and material images against that root. The standalone CLI accepts native filenames for trusted local assets.
- `assets::Library::model` retains an immutable [model](../engine/assets/include/assets/mesh.h). Nodes index ranges of unique primitives. Repeated nodes reference the same range. `Library::mesh` and `Engine::load_mesh` bake all visible instances into one geometry, including inverse-transpose normals and mirrored winding.
- `Engine::load_model` returns independent draws for each node and primitive. A draw with `world_matrix` uses that matrix in place of its position, rotation and scale. To place the entire hierarchy under an entity, use `draw.world_matrix = engine::affine::compose(parent, draw.matrix())`. The editor and player use this path.
- `Engine::load_model(path, &info)` fills `engine::ModelInfo` with transformed bounds, triangle count, perspective views and punctual lights from the active scene. Cameras use yaw and pitch plus a vertical field of view. Roll and orthographic cameras are outside this subset. For `KHR_lights_punctual`, the caller chooses which directional light to use and can pass `info.points` and `info.spots` directly to [the renderer](../engine/renderer/README.md#clustered-forward-rendering). Spotlights emit along transformed local −Z. Their half-angles are in radians and zero range is unbounded.
- `Library::last_error()` and `Engine::asset_error()` report the most recent failed load. Read the message before the next load. Failures return an empty pointer, zero handle or empty draw list. Resources added by the failed import are rolled back and earlier handles stay valid.
- The renderer batches pending vertex, index and texture transfers before shadow and scene draws. A rejected frame retains its pending data for retry. The next successful submission releases the CPU copies. Each frame slot has a separate upload command buffer and staging allocation. Imported staging can be reclaimed when that slot's submission has completed. `stats().uploads` counts successful batches, meshes, images and bytes.

### Supported source data

The importer reads glTF 2.0 and GLB. It chooses the declared default scene, otherwise the first scene. Files without scenes use all root nodes. Files without nodes use the mesh definitions. Matrix or TRS transforms, nested nonuniform scales and repeated references are supported. Triangle primitives need positions. The importer computes flat normals when missing. Textured primitives need UV0. It accepts external PNG and JPEG files, base64 image data URIs and images in buffer views.

The external `MSFT_texture_dds` path takes a `source` image index. Supported legacy DDS files contain a single 2D surface, tightly packed mip levels through 1 × 1, and opaque DXT1, DXT5 or ATI2/BC5U normal blocks. Color slots use sRGB. Packed material data uses linear BC1 or BC3. For a `-Y +X` Radiance RGBE panorama, pass its filename as the last argument to `Engine::open`. See the [reference scenes](RENDER_BENCHMARKS.md) for examples.

The built-in surface supports metallic-roughness materials, base color, normal scale, occlusion strength, emissive color and maps, emissive strength, unlit shading and `COLOR_0`. Vertex colors use normalized RGBA8. Material maps share the engine's repeating trilinear sampler with up to 8× anisotropy where available. `MASK` discards pixels in the color and shadow passes. `BLEND` uses back-to-front draw ordering with read-only depth. Imported blended draws skip shadow casting. Intersecting transparent meshes and individual objects inside an instance batch may still have sorting artifacts. Unsupported inputs include glass transmission, transformed texture coordinates, additional UV sets for material maps, Draco and compressed mesh buffers. Export core triangles for those cases. The [skeletal animation importer](ANIMATION.md) remains separate. The cooked model carries joint indices and weights. Clips and rigs still require their own source files.

### Texture lifetime

The importer accepts dimensions up to 8192 × 8192. It builds every level through 1 × 1, including odd edges. Source PNG and JPEG imports use RGBA8. Native DDS blocks can be uploaded directly. Offline compression chooses the following encodings for images at least four texels along both axes.

| Usage | Filtering | Cooked representation |
| --- | --- | --- |
| Base color and emission | Average in linear light, store sRGB | BC1 for opaque pixels or BC3 with alpha |
| Normal | Average vectors and renormalize | BC5 with positive Z reconstruction, RGBA8 for negative Z |
| Metallic-roughness and occlusion | Independent linear channels | RGBA8 to preserve packed data |

The renderer allocates descriptor pools in groups of 128 texture sets. Failed imports release their new bindings, including any empty trailing pools. Unsupported device formats expand to RGBA8 before upload. `Engine::set_texture_budget(bytes)` limits imported device image allocations. It rejects a cap below current residency. A new load exceeding the limit reports the required and available bytes. Set `UINT64_MAX` to remove the cap. `stats().textures` separates current and peak allocation size from the mip payload and its RGBA8 equivalent. It excludes staging, render targets and built-in images. The cache keeps assets until `release_assets()` or engine shutdown. See [ownership and measurements](../research/ASSETS.md).

## Verification

```powershell
ctest --test-dir build\win -R "asset_|cooked_|embedded_model|texture_test|project_material|frame_recovery|render_inputs|material_pixels" --output-on-failure
.\build\win\tests\cooked_model_test.exe
```

The [package test](../tests/asset_package.py) moves a package and hides the source before running its player. It compares the lossless capture with the original player and editor Play, checks the compressed package and exercises a missing dependency. The [renderer comparison](../tests/cooked_model.cpp) checks decoded pixels, measures compressed error and verifies one transfer batch for the entire Gatehouse.
