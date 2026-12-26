# Surface material extension entries

An opaque material can name one entry in the surface material extension table
(`OpaqueSurfaceMaterial::subsurfaceMaterialIndex`, `surfaceMaterialExtensions` in the shaders, `RtSubsurfaceMaterial` on
the CPU). Each entry is 64 bytes, read as 32 16-bit words. A material that needs more than one entry's worth of inputs
gets a second entry, its BSDF entry, at the next index.

This page lists which words hold what. The features themselves are described in their own pages:
[ClearCoatMaterial.md](ClearCoatMaterial.md), [SecondaryTexcoordLayers.md](SecondaryTexcoordLayers.md) and
`docs/RemixApi.md` ("Dielectric specular (1.10)").

## Entry A: the material's own entry

Word 0 is the flags word (`SURFACE_MATERIAL_EXTENSION_FLAG_*` in `shared_constants.h`).

| Words | Content | Flag (bit) |
| :-- | :-- | :-- |
| 0 | flags | |
| 1-12 | subsurface scattering and thin opaque inputs | absent with `NO_SUBSURFACE` (1) |
| 13-15 | albedo tint | `ALBEDO_TINT` (0) |
| 16-19 | detail normal | `DETAIL_NORMAL` (4), `DETAIL_NORMAL_TANGENT_XY` (5) |
| 20-25 | masked layer | `MASKED_LAYER` (6), mask channel (7-8) |
| 26 | clear coat weight and roughness | `CLEAR_COAT` (9) |
| 27-29 | pearlescent tint | `GRAZING_TINT` (10) |
| 30 | layer mask edge width | `LAYER_MASK_VERTEX_THRESHOLD` (12) |
| 31 | vertex weight channels | `DETAIL_NORMAL_VERTEX_WEIGHT` (11), (12) |

Bits 2-3 are the transmittance flags. Bit 13, `SURFACE_MATERIAL_EXTENSION_FLAG_BSDF_ENTRY`, says that entry B follows
at the entry's index + 1. Bit 14, `SURFACE_MATERIAL_EXTENSION_FLAG_SHADER_LAYERS`, says that the layer entries of a
layered albedo follow, after entry B when there is one: two to four for each pass mixed into the surface, up to 16
([ShaderLayers.md](ShaderLayers.md), "The record"). Bit 15 is free.

The core material side table copies words 0-15 of entry A, so a flag in word 0 is visible there too.

## Entry B: the BSDF entry

Entry B holds inputs that do not fit in entry A. Word 0 is its own flags word (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_*`).

| Words | Content | B flag (bit) |
| :-- | :-- | :-- |
| 0 | B flags | |
| 1 | coat-weight texture index ([EnergyConservingBsdf.md](EnergyConservingBsdf.md), "Coat weight sources") | `COAT_WEIGHT_TEXTURE` (2) |
| 2-5 | OpenPBR coat, unorm8 each: weight and perceptual roughness (word 2, the same bytes as entry A's word 26), colour R and G (3), colour B and IOR as `(ior - 1) / 2` (4), darkening (5, low byte) ([EnergyConservingBsdf.md](EnergyConservingBsdf.md), "Coat") | `COAT` (0) |
| 5 (high byte), 6-7 | OpenPBR fuzz, unorm8 each: roughness (word 5's high byte), weight and colour R (6), colour G and B (7) ([EnergyConservingBsdf.md](EnergyConservingBsdf.md), "Fuzz") | `FUZZ` (1); bits 6-7 reserved |
| 8 | coat roughness ramp: lower bound (low byte) and upper bound (high byte) of the base perceptual roughness, unorm8 | `COAT_ROUGHNESS_RAMP` (3) |
| 9 | the coat-weight texture's channel, 0-3 (R G B A) | `COAT_WEIGHT_TEXTURE` (2) |
| 10-11 | metal tint R and G (word 10), metal tint B (word 11, low byte), unorm8 linear ([EnergyConservingBsdf.md](EnergyConservingBsdf.md), "Metal tint (F82)"); thin-film IOR as `(ior - 1) / 2`, unorm8, 0 = the default 1.5 (word 11, high byte; "Thin film") | `METAL_TINT` (4), `THIN_FILM_IOR` (5) |
| 12-15 | reserved for the energy-conserving BSDF's inputs | |
| 16-25 | reserved for the layer list of the deferred layered materials (sType `0x4E561005`) | bit 8 reserved |
| 26-28 | dielectric F0, f16 linear RGB (`remixapi_MaterialInfoDielectricSpecularEXT`) | `DIELECTRIC_SPECULAR` (9), `DIELECTRIC_SPECULAR_DIRECT_ONLY` (10) |
| 29 | the specular occlusion texture's index | `SPECULAR_OCCLUSION_TEXTURE` (13) |
| 30 | specular occlusion: constant (low byte) and strength (high byte), unorm8 (`remixapi_MaterialInfoSpecularOcclusionEXT`) | `SPECULAR_OCCLUSION` (11) |
| 31 | OpenPBR base diffuse roughness, unorm8 in the low byte; the high byte is reserved ([EnergyConservingBsdf.md](EnergyConservingBsdf.md)) | `OPEN_PBR` (12) |

Bits 14-15 are free. `OPEN_PBR` and `COAT` are written only while `rtx.opaqueMaterial.energyConservingBsdf.mode` lets
the energy-conserving BSDF shade the material, and are read only by the `layers` kernels (`docs/ShaderVariants.md`).
`COAT` is written only for a coat whose colour, IOR or darkening differs from the default. `COAT_WEIGHT_TEXTURE` and
`COAT_ROUGHNESS_RAMP` follow the same modes and are written only when they do something (a texture; a lower bound below
the upper one); either one makes the G-buffer keep the pixel's coat weight in the layer images.

The shader reads entry B only when entry A has the `BSDF_ENTRY` flag. It then loads B's word 0 and words 24-31, one
16-byte load each. A coated material in the `layers` kernels also loads B's words 0-7 for the coat, and words 8-15 when it has coat weight
sources. A material without
entry B reads nothing more than before. Entry A reports B's coat-weight texture with its own textures
(`forEachTextureIndex`), so it is retained and released with the material.

## How the CPU keeps the pair together

- `RtSubsurfaceMaterial` keeps B's words with entry A (`setDielectricSpecular`, `setSpecularOcclusion`, `setOpenPbr`, `setCoat`, `setCoatWeightSources`) and makes the
  B entry with `bsdfEntry()`. Entry A has a B entry when any B flag is set.
- `SceneManager::trackSurfaceExtension` stores the pair with `SparseUniqueCache::trackWithSuccessors`: entry A goes in
  the cache's map, and entry B and any layer entries are appended right after it without a map entry. Entry A's hash folds in B's words, so two
  materials share a pair only when both entries match. The extension cache is never freed entry by entry, so a pair is
  never split.
- A live material update (`remixapi_UpdateMaterial`) writes entry A in place and, when it has a B entry, writes B into
  the slot after it. If that slot holds no B entry, the material is built again instead of patched.
- Entry B names no texture, so it adds nothing to texture residency. An entry without B flags keeps the hash it had
  before entry B existed.
