# Shader Variant Guide — Optional Feature Code

When adding a substantial code path for an optional feature (sky model, post-process effect, rendering mode, etc.), do **not** place `#define FEATURE_X` unconditionally at the top of every affected entry-point `.slang` file. That compiles the feature's code into every existing shader variant regardless of whether the feature is active, increasing instruction count, shader cache pressure, and compile time for all users of those shaders.

Instead, add `FEATURE_X` as a proper **variant axis** in the entry point's `//!variant` or `//!variant-matrix` block:

```slang
// Simple variant pair:
//!variant my_pass.comp
//!variant my_pass_feature.comp
//!>       FEATURE_X
//!end-variants

// Orthogonal axis in an existing matrix:
//!variant-matrix my_pass
//!> axis feature -
//!> axis feature feature FEATURE_X
//!> order ... feature
//!end-variants
```

The build system compiles separate SPIRV blobs for each variant. On the C++ side, include both generated headers and select the appropriate variant at dispatch time:

```cpp
#include <rtx_shaders/my_pass.h>
#include <rtx_shaders/my_pass_feature.h>

const bool useFeature = /* runtime check */;
return useFeature
    ? GET_SHADER_VARIANT(stage, ShaderClass, my_pass_feature)
    : GET_SHADER_VARIANT(stage, ShaderClass, my_pass);
```

If the entry point already has a complex variant matrix (many axes), adding one more doubles the compiled variant count. Prefer this cost over unconditional compilation: the shader cache takes the hit once at build time, whereas unconditional code runs in every dispatch even when the feature is disabled.

For the full variant system syntax and C++ integration pattern, see `src/dxvk/shaders/rtx/README.md`.

## Twins: one variant axis for a scene feature

A feature that only some scenes use can give the default kernels a **twin** instead of a new axis:

```slang
//!twin layers OPAQUE_MATERIAL_BSDF_LAYERS=0 integrate_nee_* !integrate_nee_nrc*
```

Each named variant (fnmatch patterns allowed; a name starting with `!` drops the variants it matches from those named before it) keeps its name and gets `OPAQUE_MATERIAL_BSDF_LAYERS=0`, so it compiles the feature out. Its twin `<name>_layers` keeps the original defines, with the feature in. The build lists every twin in `shader_twins.h` (`SHADER_TWIN(suffix, base, twin)`), and `ShaderManager::setTwinsEnabled(TwinKind::Layers, true)` makes every `getShaderVariant` for a base name return the twin. No call site changes. Kernels without a twin always carry the feature, so the rendering matches between the two. Use it when the feature's code is large and few scenes need it. A pass whose bindings differ with the feature can keep one shader class: it declares and binds the union, and the base compiles the extra declarations out (unused bindings in the layout are fine), as demodulation and the passes that read the layer images do.

A twin is built like any other variant: it has its own `.spv`, its own symbol in `rtx_shaders_data.obj` and its own header. Its cache key is its own compile command, which lacks the define its base gets, so a twin and its base never share a cache entry.

A file can have several twin lines. They apply in order, so a later line also matches the twins of the earlier ones unless a `!` pattern leaves them out. A new kind of twin needs an entry in `ShaderManager::TwinKind`. The kinds are looked up in that order, each on the result of the ones before it. The twin lines have to use the same order. A twin of an earlier kind that the later line also names gets a twin of its own (`<name>_unordered_layers`). One that the later line leaves out has to carry the later kind's code (`<name>_relief` carries the layer code).

### The `layers` twins

`OPAQUE_MATERIAL_BSDF_LAYERS` (default 1, `shared_constants.h`) holds the BSDF layer code: the clear coat ([ClearCoatMaterial.md](../documentation/ClearCoatMaterial.md)) and the per-material OpenPBR inputs of the energy-conserving BSDF ([EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md)). `RtxContext` switches the twins once per frame, after `computeFrameFeatures`, from `RtFrameFeatures::bsdfLayers()`. That is the scene bit `kSceneBsdfLayers`, which `SceneManager` sets for good once it creates a material with layers: a clear coat, or OpenPBR inputs the mode lets the new BSDF shade (`hasCreatedBsdfLayersMaterial`). A frame without such a material runs the bases. From the first frame with one, every twinned pass runs its twin, so all passes of a frame agree on which pixels have layers.

Only the kernels the default settings bind have a twin: the direct integrator (the Full, sun, no-SSS and split shade kernels), the SHaRC update kernels of the default deferred flush, the ray query SHaRC query kernels and the SHaRC closest hit kernels, NEE, ReSTIR GI final shading, the three RTXDI passes, the slim and compact PSR G-buffer kernels and the PSR prepare pass (which loads the coat words of coated pixels), the SHaRC miss kernels, the slim decal prepare kernels, ReSTIR GI temporal and spatial reuse, the light BVH selection, the NEE cache update, the RTXDI gradients and demodulation (whose twin adds the coat to the specular albedo guide and binds the material buffers, which the base declares out). NRC, OMM 2-state foliage, inline-flush SHaRC, the non-SHaRC indirect ray tracing kernels, the full (non-slim) G-buffer kernels and the debug kernels have no twin and always carry the layer code. Kernels that read no material (the volumetric passes, the split-trace direct kernel) compile the same with and without it, so they need no twin. The first frame with a layered material compiles the twins it binds.

### The `paints` twins

`OPAQUE_MATERIAL_SHADER_LAYERS` (default 1, `shared_constants.h`) holds the albedo mixed from several textures ([ShaderLayers.md](../documentation/ShaderLayers.md)). The kernels that mix it at a ray hit have a `paints` twin next to their `layers` twin: the base has neither feature, `<name>_paints` has the mixed albedo only, and `<name>_layers` has both and no `paints` twin of its own. So a scene with mixed ground and no clear coat does not pay for the BSDF layer code in every pass.

`RtFrameFeatures::shaderLayers()` binds them, the scene bit `kSceneShaderLayers`. It is set from the first frame while `rtx.worldSpaceCapture.shaderLayers` is on, since the startup prewarm then compiles the twins and not their bases, and otherwise once `SceneManager` creates a layered material (`hasCreatedShaderLayersMaterial`). The other bases of `layers` twins, such as the RTXDI passes, compile the same with and without the mixed albedo.

Kernels without a twin carry it and pay one surface flag test (`Surface::hasShaderLayers`) when no surface is layered: the hit tests it for the position footprint and the material for the layer entries. A decal hit tests it once more, for decals below the surface they were painted on (`layeredDecalLiesBelowHit`). Rays that only ask what blocks or emits light, such as visibility rays and the particles of the unordered resolve, create the material without the layers (`readsShaderLayers`), so kernels that shade nothing do not contain them.

### The `relief` twins

`OPAQUE_MATERIAL_RELIEF_EXTRAS` (default 1, `shared_constants.h`) holds two optional parts of SCCR displacement in the G-buffer: the shell march (`rtx.displacement.shell.enable`) and the wall projection (`rtx.displacement.wallProjection`). Both are off by default, and together they are almost half of a displaced G-buffer kernel. `RtFrameFeatures::reliefExtras()` binds the twins on frames with SCCR displacement while one of the two is on. The prewarm compiles them when the options are on at start-up or change (`reliefExtrasConfigured`).

The SlimPom and LeanPom kernels of the default feature set (PSR prepare with stochastic alpha) have a `relief` twin: the primary pass, the compact PSR passes and the raster first hit. These twins carry the layer code and the mixed albedo too, because their twin line comes before those of `layers` and `paints`. The other displaced kernels always carry both features.

### The `unordered` twins

`INDIRECT_UNORDERED_RESOLVE` (default 1, `shared_constants.h`) holds the particles, decals and other unordered surfaces along indirect rays. `rtx.enableUnorderedResolveInIndirectRays` is off at Medium and Low, and the kernels then never run this code. `RtFrameFeatures::indirectUnordered()` binds the twins while the option is on. It follows the options only, not the scene, so the kernels do not change from frame to frame, and the prewarm compiles the set the options need (`indirectUnorderedConfigured`).

The ray query SHaRC kernels of the default settings (the query and the update with the deferred flush, with and without displacement) have an `unordered` twin, and each of those has a `layers` and a `paints` twin of its own. The ray tracing pipeline's SHaRC kernels and the kernels without SHaRC always carry the code.

## Slim variant tables

The RayQuery G-buffer picks a slim kernel per frame from the table in `src/dxvk/rtx_render/rtx_pathtracer_gbuffer_variants.h`. A feature that changes the G-buffer's feature set (the `gbuffer_rayquery` features axis) or its mode key must either add slim entries for the new combinations or add a case to `kGbufferExpectedFull` with a one-line reason. Otherwise frames with that feature run the Full kernels without saying so.

Two checks enforce this:
- a `static_assert` in `rtx_pathtracer_gbuffer.cpp` fails the build when a combination of the frame inputs (scene 0) has neither;
- the unit test `test_gbuffer_variant_coverage` walks every combination, including every scene bit the table can remove, and lists the gaps.

At runtime, a frame whose table entry is Full logs a one-time `[GBuffer] A frame fell back to the Full G-buffer kernels` warning with its feature variant, mode key and blocking entry, and the `[Perf]` summary shows each slim level's share of the frames.
