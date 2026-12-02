# Shader lab capture contract

The Christmas tree lab in `tools/shader_lab` exercises the D3D9 shader frontend without creating scene objects through the Remix API. It is a diagnostic producer, not a renderer integration. Usage and commands are in the tool's README.

## Capture isolation

Scene draws always bind programmable SM3 vertex/pixel shaders and a vertex declaration. The app never calls `SetTransform`, `SetLight`, `SetMaterial`, `SetupCamera`, or mesh/material/instance submission APIs. Remix API use is limited to initialization/shutdown and configuration, including the explicitly selected source pixel shader for emission. It supplies no camera/register bindings or analytical light descriptions.

HLSL constants have register assignments needed by the producer. Compiled SM3 instruction streams are walked using encoded instruction lengths; COMMENT tokens and their complete payloads are removed before `CreateVertexShader` or `CreatePixelShader`. This removes CTAB names as well as compiler comments. DEF literals are preserved even when their bit patterns resemble opcodes. Live edits must preserve the documented bindings and entry-point interface; diagnostics report compiler/device rejection.

Each session selects a freshly written profile before runtime load and uses its own working directory, empty DXVK config, logs, captures, and empty mods directory. No explicit matrix, register, sampler, normal-output, or texture-category binding is authored. Register locations and transforms appear only in shader execution and diagnostic records. The runtime can save discoveries during the session; those are not copied into a new run.

DXVK shader/pipeline caches use a shared `shader-cache` directory beside the executable. These compiler caches contain no authored camera bindings and can be reused across isolated capture sessions.

## Variants and evidence

Four position-transform layouts are crossed with two register ranges and two matrix-storage conventions. A separate ordinary object transform is used for normal/tangent calculation, including in the MVP position case. It is legitimate shader data, not an out-of-band camera hint. Every scene object has a non-identity placement; no identity object is intentionally inserted to expose a combined camera directly.

The CPU keeps known transforms for drawing and sampled offline records. These records never enter capture. All layouts have equivalent original projection math. A persistent world cannot always be uniquely inferred from combined transforms, so visual validity and detector confidence must be assessed separately.

The lab does not reset detector internals when switching shader layouts. Failure to recover after a live switch is a reproducible runtime limitation. Starting a new run with the saved layout provides a clean bootstrap comparison.

## Detailed procedural scene

`TreeBuilder` deterministically constructs tapered trunk/branch tubes, 128,790 triangular needle solids, crossed needle cards, decoration placements, and a faceted star. The wire follows 54 supports sampled from actual branch centerlines, with gravitational sag between supports and short drops to 80 bulbs. Supports alternate their traversal direction on selected tiers. The 3D-needle tree has 496,894 triangles before separate decorations. All scene index buffers use 32-bit indices; the dense needle mesh exceeds 65,535 vertices. Needle-card mode substitutes only the foliage representation and retains the same branch structure. Both representations are uploaded at startup and switch without device recreation.

Five original 512-square texture maps supply bark, needle alpha, ornament etching, wood, and wrapping. A small white texture supplies solid material factors. No third-party assets are consumed. Additional stripped pixel shaders exercise diffuse lighting, directional gloss, alpha discard, and animated bright bulbs. Their calculations are producer behavior, not imported Remix light/material hints. Native shading is illustrative rather than a physically based material reference.

State format 4 stores scene/foliage selection, night mode, source vertex lighting, emission selection/scale, and twinkle selection. Versions 1–3 load with twinkle disabled. Versions 1/2 retain the original daylight behavior; version 1 retains the simple scene. Scene assets and shader math come from the current build. Records identify these selections so comparisons do not mix different inputs.

## Shader lighting experiment

The lab profile enables opt-in lit material recovery, instruction-based vertex lights, and selected shader emission. Night mode disables the fallback light and automatic exposure. The original vertex shader contains four Lambert point lights, whose positions are attached to generated bulbs. Their positions, RGB coefficients and squared-range attenuation are ordinary anonymous shader constants. The runtime recognizes their instruction dependencies and validates their coordinate space against replayed positions; the producer supplies no binding metadata. The source-light checkbox switches between two sets of 16 camera layouts. Captured material colors use the original input COLOR0 only when that draw's light extraction succeeds, retaining original alpha and leaving the original raster shader unchanged.

The emission selector explicitly tags the chosen stripped pixel bytecode hash using the runtime's generic shader-emission option. Each bulb receives a deterministic random fixed tint from a red/green/blue/amber incandescent-style palette. Vertex source lights inherit the corresponding bulb's tint and phase. Both shaders calculate gentle brightness variation and filament warming from effect time; the CPU supplies time, enable, phase and fixed tint constants without calculating animated RGB. Runtime constant math is evaluated for each draw; texture sampling stays in the ray-traced material. Pausing or stepping effect time freezes or advances both paths together. Emission selection is intentional authored input, separate from automatic camera and vertex-light recovery. See [ShaderLightingCapture.md](ShaderLightingCapture.md) for supported patterns and limits.

## Time, reload, and observations

Effect animation advances in fixed 1/60-second ticks. Interactive rendering accumulates elapsed time; smoke rendering advances exactly one tick per frame. Single step advances effect time only. Camera-path time is independent so effect pause permits movement tests. State files preserve both clocks, camera controls, and selected cases.

Shader reload compiles and creates all replacement shader objects before replacing the active set. Failure leaves the complete previous generation active. Reload and state/control changes occur outside BeginScene/EndScene. Successful reloads record stripped bytecode hashes for linking observations to the actual shaders.

Automatic checks establish producer correctness and lifecycle only. Manual classifications must verify camera-relative motion, world stability, object completeness, and intended material math. Matching screen projections alone cannot prove world-space capture. Base capture may produce artifacts when custom capture is disabled; that is not evidence of successful reconstruction. A custom capture inspector is not included.

Native GPU comparison freezes deformation and particles and draws all 16 camera variants against the same scene, separately with source vertex lighting enabled and disabled. Images must remain nonuniform, have mean RGB error below one 8-bit level, and have fewer than two percent of pixels differing by more than eight levels in any channel. This checks the producer's register/storage conventions independently of Remix. Backbuffer readback follows Present with COPY swap behavior to include end-of-frame injection without relying on undefined discarded-buffer contents.
