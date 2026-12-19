# Surface Wetness

While it rains, surfaces open to the sky get wet: porous surfaces darken and every surface turns glossy, as a film
of water does. Surfaces under cover stay dry. The code is `src/dxvk/rtx_render/rtx_wetness.{h,cpp}`, the shading
`src/dxvk/shaders/rtx/algorithm/wetness.slangh` and the cover map pass `rtx/pass/wetness/wetness_cover_map.comp.slang`.
Settings are `rtx.wetness.*` (see `RtxOptions.md`), in the Remix menu under RTX Volumetrics (Global) > Surface
Wetness.

## Amount over time

The target wetness is the weather's rain amount (`RtxRasterParticles::weatherPrecipitation`: `__precip.amount`, else
the sky provider's `weather.rain`, plus `rtx.rasterParticles.rain`), or the game's own wetness when it sets the game
value `__precip.wetness` (0..1), plus `rtx.wetness.amount`. The wetness moves toward the target at
`1 / rtx.wetness.wetSeconds` per second while it rises and `1 / rtx.wetness.drySeconds` while it falls, on the scene
clock (`__precip.timeScale` 0 holds it). The applied wetness is that times `__precip.scale`, so an interior shows
none while the outdoors keeps drying at its own pace. It reaches the shaders as `RaytraceArgs::wetnessAmount`; 0 skips
the shading work.

## Cover map

A camera-centred map of 256 x 256 cells (`rtx.wetness.coverCellMeters`, 0.5 m: 128 m across) stores, per cell, the
height along the scene's up axis of the highest surface there. Each frame `rtx.wetness.coverRaysPerFrame` cells are
refreshed with one ray straight down from 500 m above the camera against this frame's TLAS. Opaque surfaces and glass
keep the rain off. An alpha-tested surface does where its texture, read over a sixteenth of its width, is solid and it
lies at least 1.5 m above what is below it: roofs and awnings with holes cover the ground, while grass does not and
sparse foliage mostly does not. Where an opacity micromap marks a hole, the ray passes whatever the coarse read says,
so a cell under a real hole can be wet. The test is in `rtx/algorithm/precipitation_cover.slangh`. The map is read the next
frame. Cells are stored at their world cell index modulo 256 with the cell's key, so a moving camera keeps what it
has and new cells fill within a few frames; a cell the map does not hold yet counts as covered.

A surface point is open to the sky when it lies no more than `rtx.wetness.coverBiasMeters` below the highest surface
of its cell: the test is soft over that distance and bilinear over the four nearest cells.

## Shading

In `opaqueSurfaceMaterialInteractionCreate`, after the material's albedo, roughness and metallic are known:

- the wetness at the point is the applied wetness, times the open-sky share, times the facing: 1 for upward
  surfaces, `rtx.wetness.verticalShare` for vertical ones, 0 for surfaces facing down;
- the porosity is the perceptual roughness mapped from 0.1..0.6 to 0..1, times 1 - metallic;
- the albedo is multiplied by `lerp(1, rtx.wetness.darkening, wetness x porosity)`;
- the perceptual roughness moves toward `rtx.wetness.roughness` by the wetness (never rougher than it was).

Particle billboards (`Surface::isParticle`) stay dry: a wet look on a smoke or spark card only darkens it.

The shading normal is not changed, and there are no puddles yet. With `rtx.wetness.asCoat`, pixels the
energy-conserving BSDF shades get a water coat instead (next section).

## Wetness as a coat

| Pixel is shaded by | Wetness is |
|---|---|
| the legacy BSDF (mode Legacy, or Opt-in and the material has not opted in) | the plain wetness of "Shading" |
| the energy-conserving BSDF, `rtx.wetness.asCoat` off | the plain wetness |
| the energy-conserving BSDF, `rtx.wetness.asCoat` on | a water coat: an OpenPBR coat with water's IOR over the base, porous bases darkened, base roughness not lowered |

"Shaded by the energy-conserving BSDF" is mode All, or mode Opt-in and the material's extension entry has
`SURFACE_MATERIAL_EXTENSION_FLAG_OPEN_PBR` (see `EnergyConservingBsdf.md`). Matte surfaces keep the plain wetness.
The amount, the cover map and the timing are shared by both paths.

### Coat words

A coat is three packed words on the interaction (`coatData0`, `coatData1`, `fuzzData`), entry B's for a material
coat. A wet pixel merges the water into them, with `wc = wetness x rtx.wetness.coatWeight`, `rm` the material coat's
perceptual roughness and `rw = rtx.wetness.roughness`:

| Field | Material has a coat | No material coat |
|---|---|---|
| weight | `max(material weight, wc)` | `wc` |
| roughness | `rm` moved toward `min(rm, rw)` by `wc / weight` | `rw` |
| colour, IOR | the material's | white, IOR byte 42 (1.329) |
| fuzz | the material's | entry B's if there is one, else none |

Weight and roughness are rounded to bytes. The pixel gets `OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_OPEN_PBR_LAYERS`
(bit 5) whenever the weight byte is above 0, without `..._OPEN_PBR` (bit 4) when the material has no OpenPBR
inputs, and the G-buffer stores weight and roughness in the layer image as for any coat. The water's constant words
and the merge arithmetic are in `rtx/utility/bsdf_water_coat.h`, shared with the unit test
`test_bsdf_water_coat.cpp`.

Readers of the G-buffer rebuild the words with `bsdfLayerCoatData0` / `bsdfLayerCoatData1` / `bsdfLayerFuzzData`:
entry B's where the material has a coat, the water's otherwise, and the texel supplies weight and roughness. Two
invariants of the layer code no longer hold, and every reader handles them:

1. Bit 5 does not imply an entry B. Readers test `SURFACE_MATERIAL_EXTENSION_FLAG_BSDF_ENTRY` before reading index + 1.
2. Bit 5 does not imply bit 4. The layer load is a block of its own, not nested in the OpenPBR block.

### Base under the coat

The base gets what every coat does to it: the dielectric F0 scaled for the coat's IOR, and the roughening by the
coat. The albedo darkens by `opaqueCoatCalcDarkening`, baked in at creation:

- the material coat by its own weight and darkening, as on a dry pixel;
- the water by the part of `wc` above the material coat's weight, with darkening `porosity x strength` and water's
  IOR. Porosity is that of "Shading", from the roughness before the coat. Strength is
  `saturate((1 - rtx.wetness.darkening) / 0.35)`: the default 0.65 gives the full darkening, 1 none.

### Kernels, constants and RTXDI

The coat code is only in the `layers` twins (`EnergyConservingBsdf.md`, "Layers variant"). `RaytraceArgs::wetnessCoat`
carries bit 0 (the coat is active this frame) and the weight as unorm8 in bits 8 to 15. `RtxWetness::update` sets bit
0 when wetness applies and `RtxWetness::coatPossible` holds: `rtx.wetness.enable` and `asCoat`, and mode All, or mode
Opt-in once a material with OpenPBR inputs has been created under Opt-in. `SceneManager::hasCreatedOpenPbrMaterial` is
per mode, since mode All gives OpenPBR inputs to materials that have not opted in. The first such frame latches
`RtxWetness::coatSeen`, which adds the scene bit `layers` until restart, so the frame whose constants first carry the
coat also binds the twins, and a shower that stops does not swap kernels back.

On a frame without the `layers` scene bit (mode Legacy) the runtime clears `wetnessCoat` in the constants, as it
clears `enableSplitCoatPsr`. The layer images may not exist then, and kernels that carry the layer code without a
twin (all of them in a `-Dshader_twins=false` build) would otherwise take the coat path.

Known limit: while a `layers` twin is still compiling (`rtx.shader.slimFallbackWhileCompiling`), its default variant
can stand in for it. A `layers` G-buffer kernel has then already skipped the plain wetness and darkened the albedo for
the coat, so for those frames wet surfaces show the darkened albedo without the coat on the passes that run the
stand-in. The prewarm makes this rare: it only happens when the twins were not ready at the first wet frame.

While bit 0 is set, the G-buffer writes the layer texel for every surface (0 without a coat). The RTXDI surface
(`RAB_GetGBufferSurface`) has no interaction flags, so it takes a texel weight above 0 on a material without its own
coat as water. ReSTIR GI temporal and spatial reuse have no layer image, and their target function ignores the water
coat. Final shading has it.

While `coatPossible` holds (or a layered material is possible, `EnergyConservingBsdf.md`, "Layers variant"), the prewarm registers the `layers` twins as well, with a twin suffix of its own thread
(`ShaderManager::ScopedThreadTwinSuffix`), so the first rain does not compile them. The prewarm runs again when the
first OpenPBR material makes the coat possible in mode Opt-in.

## Not handled yet

- Puddles in flat, low areas, and ripples.
- Wet surfaces under cover near the edges of roofs (driven rain), and surfaces that rain reaches sideways.
- Translucent and decal materials stay as they are.
