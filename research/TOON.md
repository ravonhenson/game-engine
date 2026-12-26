# Windward Gate · stylized rendering

![Two shield lines at Windward Gate](results/windward-m35/toon.png)

The courtyard study combines broad, faceted shapes with atmospheric depth. Red and teal identify the two factions. Matching devices on shields and standards help the eye group the soldiers. A cool shadow ramp separates the armor from the warm road. Only the guards receive silhouette ink, so the grass, trees and battlements stay quiet.

## Run and compare

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=ON
cmake --build build/release -j
./build/release/windward
```

Press **T** to switch between toon and PBR at the current camera position. **O** toggles the toon outlines. Use WASD to move, left drag to look, Q/E to descend or ascend, Shift for speed and Escape to leave.

The [courtyard generator](../tools/courtyard.py) bakes the castle, foliage, flags and 24 posed guards into two glTF assets grouped by material. Running `python3 tools/courtyard.py` regenerates them. This is a static art and shader test. The guards have no independent animation or simulation, so these timings cannot establish player capacity.

## Shader controls

[Sandbox styles](../apps/sandbox/styles.h) · [Toon lighting](../apps/sandbox/shaders/toon.frag) · [Outline pass](../apps/sandbox/shaders/toon_resolve.frag)

- Pass `sandbox::programs` to `Engine::open`. Select `sandbox::toon`, `sandbox::pbr` or `sandbox::unlit` in `sandbox::Style::effect`. Pass `style.apply(light)` to the renderer. A material can override the surface selection through `Material::effect`.
- Tune four linear RGB multipliers and three ascending thresholds in `sandbox::Style::ramp`. The uniform ramp supports live changes without recompiling shaders or loading another texture. Softness controls the width of band transitions.
- Geometric face normals come from position derivatives. The lighting shader combines the shadow map with these normals, draws roughness-dependent specular bands and adds a directional rim. Fog uses view depth with a five-unit clear zone.
- Call `sandbox::outline(draw.material)` on selected draws. The opaque HDR alpha channel stores signed view depth for toon surfaces, reserving zero for sky and one for PBR or unlit. Four neighboring depth taps detect silhouettes. Ink fades with distance. Set `outline_pixels` to zero to disable it or choose a radius of one to four physical pixels. This encoding is for opaque materials only.

## Matched comparison

```sh
python3 -B tools/profile_gatehouse.py --scene windward
```

The script saves images and a JSON report to `build/release/windward-captures/`. The frame log stays in `build/release/windward.log`. The recorded run used the Apple M5, MoltenVK 1.4.2, Release, validation enabled, FIFO, 1920×1080 and exposure 1. Each variant used 46 draw items, the same camera and geometry, 60 warm-up frames and 240 timed frames. PNG readback happened outside the timed frames.

| Capture | GPU P50 | GPU P99 | Frame P99 |
| --- | ---: | ---: | ---: |
| [Toon](results/windward-m35/toon.png) | 2.705 ms | 3.782 ms | 8.894 ms |
| [PBR](results/windward-m35/pbr.png) | 2.459 ms | 4.551 ms | 9.459 ms |
| [Toon without outlines](results/windward-m35/no-ink.png) | 2.382 ms | 2.989 ms | 9.217 ms |
| [Toon without fog](results/windward-m35/no-fog.png) | 2.396 ms | 3.422 ms | 9.375 ms |

[Recorded report and image digests](results/windward-m35/report.json). No validation errors or tracked device allocations occurred during the measured loops. Toon had a lower GPU P99 and a higher median than PBR in this run. This comparison includes the sky and finishing passes. The single ordered sweep and FIFO pacing limit conclusions about isolated shader costs. Disabling fog sets its density to zero and leaves the arithmetic in the shader.
