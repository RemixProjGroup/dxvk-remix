# Toolkits

A toolkit opens a capture, lets you author replacements, and writes the mod's USD layers. Remix Plus reads the same
USD mod format as upstream RTX Remix, so the usual tools work. Two are in use:

| Tool | Made by | Repository |
| :-- | :-- | :-- |
| RTX Remix Toolkit | NVIDIA | [NVIDIAGameWorks/toolkit-remix](https://github.com/NVIDIAGameWorks/toolkit-remix) |
| OpenToolkit | OpenRenderCollective | [OpenRenderCollective/OpenToolkit](https://github.com/OpenRenderCollective/OpenToolkit) |

Remix Plus is not affiliated with NVIDIA, and NVIDIA's toolkit knows nothing about Remix Plus. Remix Plus does not ship
either tool.

## NVIDIA's RTX Remix Toolkit

The official authoring tool for RTX Remix: it opens captures, ingests textures and models, edits materials, meshes and
lights, builds Remix Logic graphs and packages mods
([Remix Logic tutorials](https://docs.omniverse.nvidia.com/kit/docs/rtx_remix/latest/docs/howto/learning-logic.html)).

With Remix Plus:

- What it authors with the features Remix Plus shares with upstream works: materials through the MDL inputs, meshes,
  lights, graphs, and mod dependencies (`lightspeed_mod_dependencies`), which Remix Plus uses for its
  [mod order](../../documentation/RemixModOrder.md).
- Features upstream added after the fork and Remix Plus has not ported (see the
  [upstream review log](../../docs/upstream-sync.md)) may not work.

As far as the Remix Plus documents and MDL files show (not tested against the toolkit):

- It shows only inputs that are in the MDL files. The Remix Plus [texture transform](materials.md#texture-transforms)
  inputs use upstream's names, so it can author them where its MDL has them.
- The Remix Plus material inputs that are not in the MDL files (`albedo_tint`, `roughness_encoding`,
  `specular_metal_*`, `enable_emission_animated_only`) and the light gobo attributes are not in its panels. You can
  add them by editing the USD layer by hand; the runtime reads them.
- The Remix Plus Logic components (Game Value Read Number and Bool) appear in its graph editor only after you copy
  their schema files into the toolkit, as [Remix Logic](../../documentation/RemixLogic.md#component-schema) describes.
  The schemas are in [`src/ogn/lightspeed.trex.logic/`](../../src/ogn/lightspeed.trex.logic/GameValueReadNumber.ogn).
- Its packaging does not write ownership files. Run `remix_mod_owners` on the packaged mod
  ([Packaging mods](../../documentation/RemixModPackaging.md)).
- Its viewport renders with the runtime that comes with the toolkit, not with Remix Plus, so Remix Plus features do not
  show there. Check them in the game.

## OpenToolkit

OpenToolkit is a community alternative to NVIDIA's toolkit that supports Remix Plus and OpenRemix. It renders its
viewport with the Remix runtime you point it at, and with Remix Plus it uses a renderer built against the Remix Plus
API, so many Remix Plus material features show in the viewport.

What its public version authors for Remix Plus today:

| Feature | In the material panel | Works in game with Remix Plus |
| :-- | :-- | :-- |
| Albedo tint (`albedo_tint`) | Yes | Yes |
| Roughness map encoding (`roughness_encoding`) | Yes | Yes |
| Metalness from a specular map (`specular_metal_*`) | Yes | Yes |
| Emissive-only sprite animation (`enable_emission_animated_only`) | Yes | Yes |
| Texture transforms (`texture_*`) | Yes | Yes |
| DLSS control mask (`enable_dlss_control_mask`, `dlss_control_mask_*`) | Yes | Yes |
| Clear coat and pearlescent (`clear_coat_*`, `pearlescent_*`) | Yes | Yes (see [Materials](materials.md#clear-coat-and-pearlescent-tint)) |
| Energy-conserving BSDF inputs (`bsdf_model`, `specular_*`, `base_diffuse_roughness`, `fuzz_*`, `thin_film_ior`, the newer `clear_coat_*` inputs) | Not checked | Yes, while `rtx.opaqueMaterial.energyConservingBsdf.mode` is not Legacy (see [Materials](materials.md#energy-conserving-bsdf-and-openpbr-inputs)) |
| Sky-lit particle (`sky_lit_particle`) | Yes | Yes, in development builds (see [Lights](lights.md#sky-lit-particles)) |

It also opens captures, ingests models and textures, places lights and packages a mod. It does not yet author light
gobos, edit Remix Logic graphs, or write ownership files.

## What no toolkit authors yet

These Remix Plus features are authored by hand, in USD or config files:

| Feature | Where | Page |
| :-- | :-- | :-- |
| Light gobos | `inputs:shaping:gobo:*` on sphere lights with shaping | [Light gobos (setup)](../../docs/LightGobos.md) |
| Ownership files | `remix_mod_owners` after packaging | [Packaging mods](../../documentation/RemixModPackaging.md) |
| Weather presets | `rtx-remix/weather/<name>.conf`, or the in-game editor | [Weather presets](weather-presets.md) |
| RemixFX effects | `.remixfx.slang` files | [Post-processing effects](post-processing.md) |
| Game Value Read components | NVIDIA's toolkit with the copied schemas, or by hand | [Remix Logic](remix-logic.md) |
| Texture categories and runtime options | `rtx.conf`, or the developer menu | [Texture categories](texture-categories.md) |
