# Export a macOS game

Save the project and star its startup scene in the [editor](EDITOR.md#work-with-scenes).
Export reads the saved files directly. The editor can stay closed.

Use the [macOS graphics build prerequisites](../README.md#macos-graphics-build).
Only build a trusted project. Its `src/game.cpp` is compiled into both the
exporter and player and runs when they register the game.

```sh
game="$HOME/Games/My Game"
out="$HOME/Exports/My Game"
cmake -S . -B build/my-game -DCMAKE_BUILD_TYPE=Release \
  -DENGINE_GAME_PROJECT="$game" -DENGINE_BUILD_GRAPHICS=ON -DENGINE_BUILD_TOOLS=OFF
cmake --build build/my-game --target package_game --parallel 3
./build/my-game/package_game "$out"
"$out/player"
```

Choose a new output folder outside the project. Rebuild the target when
changing C++ or engine shaders. Re-export after changing any game files.
For development, `./build/my-game/player "$game"` still opens the saved
project using the built-in shaders.

Move the whole output folder together. The directory name and working
directory can change. Keep the executable named `player` alongside
`project.toml`. Launch without a project argument to play the manifest's
`start_scene`. Escape exits. To render a single frame after 60 ticks, run
`"$out/player" --preview frame.png` with a new PNG filename.

## What travels with the game

- The player includes the project module. The export copies the manifest,
  every scene listed by the project, and the full `assets/` tree, including
  glTF buffers. Keep all dependent files there. Use regular files and
  directories in the asset tree. Export rejects symlinks, invalid scene data,
  and missing model or texture files named in Mesh components.
- The `shaders/` folder contains the compiled engine SPIR-V files. If the
  project has `shaders/scene.frag`, export runs `glslc` on it and replaces
  only the package's `scene.frag.spv`. Follow the existing
  [surface interface](../engine/renderer/shaders/surface.glsl). Quoted
  includes resolve relative to the including file, then in the engine
  shader directory. A compilation error stops export and prints the compiler
  diagnostics. The player never substitutes a build-tree file for a missing
  packaged shader.

## Runtime requirements

This is a folder for a compatible Mac, without a signed distribution
bundle or bundled Vulkan runtime. The target Mac needs the Vulkan 1.3
loader (`libvulkan.1.dylib`), MoltenVK and its ICD manifest, and the
Khronos validation layer (`VK_LAYER_KHRONOS_validation`), even in Release.
The Vulkan SDK system installation supplies these on the test Mac.
Check loader linkage with `otool -L "$out/player"` and search paths with
`otool -l "$out/player" | grep -A2 LC_RPATH`. The tested loader path was
`/usr/local/lib`. Playing needs no build tree, game source, editor or shader compiler.

## Verify relocation

Run the first command with a new scratch directory. The second needs the
macOS desktop and briefly opens player windows.

```sh
python3 tools/package/test.py build/package-check
python3 tools/package/test.py build/package-check --desktop
```

The fixture exports with and without a project shader and checks a broken
include. The desktop test hides a packaged shader while the original is
available, then hides the source project and build directory and launches
from an unrelated working directory. It compares the default image with
ordinary playback and samples the custom shader's output on a textured
glTF box moved into view by the project's system in the starred scene.
