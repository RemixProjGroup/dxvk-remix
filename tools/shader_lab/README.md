# Christmas Tree D3D9 Shader Lab

A standalone x64 Shader Model 3 scene for exploring generic camera discovery and material translation. The default scene is a detailed procedural fir with 128,790 individual needles, tapered branches, ornaments, a light string, and a faceted star. Geometry goes through ordinary D3D9 draws. The app does not submit a camera or scene through the Remix API.

## Build and run

From the repository root in PowerShell:

```powershell
.\tools\shader_lab\build.ps1
.\tools\shader_lab\launch.ps1
```

Requires Visual Studio C++ desktop tools, a Windows SDK, and `d3dcompiler_47.dll` (normally included with Windows). The executable, editable shader copies, and launcher are built into `_output/shader-lab`. The launcher uses the complete runtime in `_output` by default.

```powershell
# Independent original rendering through Windows D3D9:
.\tools\shader_lab\launch.ps1 -SystemD3D9
# Alpha-cutout foliage variant:
.\tools\shader_lab\launch.ps1 -NeedleCards
# Original simple diagnostic tree:
.\tools\shader_lab\launch.ps1 -SimpleTree
# Daylight comparison, or isolate the two shader-lighting sources:
.\tools\shader_lab\launch.ps1 -Daylight
.\tools\shader_lab\launch.ps1 -NoEmission
.\tools\shader_lab\launch.ps1 -NoVertexLights
# Another complete runtime directory:
.\tools\shader_lab\launch.ps1 -Runtime 'D:\path\to\runtime'
# Legacy capture control, with custom world-space capture disabled:
.\tools\shader_lab\launch.ps1 -CaptureOff
# Restore the exact selected cases, camera pose, and animation clocks:
.\tools\shader_lab\launch.ps1 -LoadState 'D:\path\to\reproduction.state'
```

The output directory also contains `launch.ps1` and a double-clickable `launch.cmd`, usable without the source tree. The EXE itself can also be launched directly.

## Live controls

- Use the separate controls window to select camera layouts and ornament/present material cases. No control panel geometry is drawn into the scene.
- Detailed fir / simple tree and 3D needles / alpha needle cards switch live. The detailed tree has 496,894 tree triangles in 3D-needle mode, excluding separate decorations; its card foliage has 13,068 triangles. The wire sags between 54 actual branch supports, with 80 bulbs hanging from short drops. Wire, bulbs and ornaments follow the tree sway. Bark, needle masks, ornament etching, wood, and wrapping textures are generated locally. All geometry and textures are original procedural assets; no downloads or third-party asset licences are required.
- Night mode starts with no fallback sun and fixed exposure. Toggle the original vertex-shader point lighting or selected-shader emission independently. Four source lights are ordinary vertex-shader calculations at generated bulb positions. The runtime must discover their math and coordinate space. The emission selector explicitly tags one compiled pixel shader; the default is the animated bulb shader. Change its scale in the panel. F5 retags that selection after compilation.
- Bulbs use a deterministic random mix of red, green, blue and amber tints, with softened colors chosen for a colored-glass incandescent appearance. Each bulb keeps its assigned color. The four source lights inherit their corresponding bulb's tint. **Bulb twinkle** adds a gentle brightness variation and slight warming as the filament dims; pause/step controls hold or advance it. Disabling twinkle keeps the same colored palette steady. Animated math remains in the original shaders and is recovered by the runtime.
- Drag the scene to orbit; wheel zooms; WASD moves the camera target horizontally and Q/E vertically. Enable the repeatable camera path to test motion. Dragging disables that path.
- Space pauses effect animation. Right Arrow advances it by exactly 1/60 second. The camera remains usable while effects are paused.
- F5 reloads the editable `shaders/scene_vs.hlsl` and `scene_ps.hlsl` beside the executable. All variants are compiled before any working shader is replaced. Compiler errors appear in the panel; previous shaders remain active.
- R switches Remix ray tracing on/off without restarting. The raster view is still running through the selected Remix runtime; use `-SystemD3D9` for an independent reference.
- Custom capture ON/OFF is a separate control. It changes the world-space capture path, not the application's D3D9 rendering. The legacy path may draw artifacts; those are not a successful reconstruction.
- Save reproduction writes `reproduction.state` in the session directory. Load reproduction reloads that file. `last.state` is saved on normal exit.
- Save scene BMP captures the scene backbuffer. Supported/Failed/Inconclusive buttons record **manual observations**, not automatic verdicts.

Shader edits are live. Changes to compiled Remix C++ normally require restarting the lab. Saved state restores a reproduction quickly; keep matching shader edits separately. Rebuilding the lab refreshes its shader copies from the source tree.

## Cases

Camera choices: separate model/view/projection, model plus view-projection, model-view plus projection, and per-object MVP. Each has relocated-register and transposed-storage variants. Objects use non-identity placements. There is no camera-only identity model drawn to seed discovery. Optional large coordinates put the world at x = 100,000. Branch sway happens in the vertex shader; snow uses shader discard and alpha blending.

Material choices affect ornaments and presents: texture alone, texture times tint, texture times vertex color, animated UVs, procedural two-texture blending, tangent-space normal mapping, animated clipping, and directional lighting/gloss math. The detailed tree also uses a separate lit foliage/bark shader, an alpha-discard foliage shader, and an animated bright-bulb shader. These are original pixel calculations. The app tags only the explicitly selected shader for emission; it supplies no camera bindings or analytical light objects. Some cases intentionally exceed the current translator. Differences in lighting alone are not material failures. The clipped present is a surface-mask test, not generated cut geometry or interior caps.

3D needles intentionally exercise subpixel geometry and can look grainy in the un-antialiased native reference. The alpha-card mode tests a distinct representation rather than pretending to have identical geometry. Both modes share the same branch structure, textures, camera controls, and capture contract.

MVP-only positions may not provide enough evidence to identify a persistent world. Live layout changes may also expose missing detector rediscovery. Record these as failed or inconclusive rather than supplying bindings to make them pass.

## Checks and session files

```powershell
.\tools\shader_lab\test.ps1                  # CPU/compiler only; no GPU device
.\tools\shader_lab\test.ps1 -Gpu             # Also runs hidden Windows D3D9 smoke
.\tools\shader_lab\test.ps1 -Gpu -Remix      # Also runs hidden Remix lifecycle smoke
```

CPU checks compile all 32 VS variants (16 camera layouts with/without source vertex lighting) and 12 PS cases, verify metadata stripping without corrupting instruction literals, reject truncated bytecode, compare camera-layout math, validate generated mesh indices/positions and needle-mask coverage, and check state persistence and stepping. GPU smoke exercises shader replacement/failure, save/load, stepping, scene/foliage/layout switches, and screenshots. The system-D3D9 images must contain nonuniform pixels. A passing smoke means the **app ran**, not that Remix correctly captured every effect.

Each run gets a new `sessions/<timestamp>-<process-id>` directory (or `--output DIR`):

- `session.log`: shader hashes/generations, metadata sizes, state events, errors, and lifecycle results.
- `ground_truth.jsonl`: sampled original camera/projection and object transforms, for offline comparison only. Vertex deformation remains defined by the shader and effect time.
- `rtx.conf`: generic capture/discovery/logging, material recovery, vertex lights, exposure and fallback-light settings. Emission selection is applied live and retained in reproduction state. The initial profile contains no authored camera/register bindings. Remix can subsequently write discoveries here; the next default launch starts clean.
- `observations.csv`: manual classification with frame, camera variant, material, shader generation, RT/capture state, scene/foliage selection, night mode, source vertex lighting, emission enable/selection/scale, and twinkle selection.
- BMPs and saved state files for reproductions.

State version 4 stores detailed-tree/needle-card selection, lighting choices, and twinkle selection. Versions 1–3 load with twinkle disabled. Versions 1/2 retain daylight and disabled new lighting sources; version 1 retains the simple scene. Scene assets and shader math come from the current lab build. Ground-truth and manual observation records include the scene/foliage and lighting selections.

GPU checks render each of the three scene/foliage combinations through all 16 camera shader layouts with source vertex lighting both on and off (96 comparisons) using Windows D3D9 and compare RGB pixels with a small rounding tolerance. Scene BMPs are read after presentation from a preserved backbuffer, so Remix's Present-time injection can appear in the capture. The first Remix run may spend additional time compiling renderer pipelines, including during shutdown.

`--help` lists executable flags. The runtime is loaded by absolute path; system-D3D9 mode explicitly loads Windows' system DLL. Runtime dependencies must remain beside its DLL.

For a stable diagnostic shot without smoke-test scene switches, use `--frames 361 --screenshot-frame 359 --load-state FILE` on the executable. A paused reproduction holds effect time and camera pose while discovery and rendering continue. The requested shot is a backbuffer readback after Present; compare it with the runtime's final output when diagnosing injection/presentation differences.

Compiler caches are kept separately in `shader-cache` beside the executable so clean capture profiles do not require throwing away reusable shader/pipeline caches.

The lab enables three new opt-in runtime experiments: lit material recovery, selected-shader emission, and instruction-based vertex point lights. The emitter evaluator supports uniform RGB math, optionally multiplied by one unchanged-UV 2D texture; varying, blended, discarded, or UV-warped output is rejected. Vertex light recovery currently supports a bounded Lambert/squared-range pattern. This does not execute arbitrary game shaders or convert fog to volumes. See [the lighting tools guide](../../documentation/ShaderLightingTools.md) and [the capture contract](../../documentation/ShaderLab.md).
