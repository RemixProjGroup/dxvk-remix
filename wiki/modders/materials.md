# Materials

A material replacement is a shader prim under `/RootNode/Looks/mat_<HASH>` whose `inputs:*` attributes set the
material's parameters. Remix has three material types, each with its own MDL: `AperturePBR_Opacity` (opaque),
`AperturePBR_Translucent` and `AperturePBR_Portal`. Only the inputs you author change; every other input keeps its
default. The runtime reads the inputs and their ranges from one table per type,
[`rtx_material_data.h`](../../src/dxvk/rtx_render/rtx_material_data.h), and clamps each value to its range.

## Material types

| Type | MDL | Use |
| :-- | :-- | :-- |
| Opaque | `AperturePBR_Opacity` | Almost everything: metals, plastics, stone, skin (with subsurface scattering), alpha-tested and alpha-blended surfaces, emissive surfaces, thin film. |
| Translucent | `AperturePBR_Translucent` | Glass, water and other surfaces light passes through and refracts in (`ior_constant`, `transmittance_color`, `thin_walled`). |
| Portal | `AperturePBR_Portal` | Ray portals: surfaces that rays pass through to a linked portal (`portal_index`). |

## Main opaque parameters

| Input | Default | Range | Meaning |
| :-- | :-- | :-- | :-- |
| `diffuse_texture` / `diffuse_color_constant` | none / (0.2, 0.2, 0.2) | 0 to 1 | Albedo, with opacity in the texture's alpha. |
| `opacity_constant` | 1 | 0 to 1 | Opacity without a texture. |
| `reflectionroughness_texture` / `reflection_roughness_constant` | none / 0.5 | 0 to 1 | Perceptual roughness. |
| `metallic_texture` / `metallic_constant` | none / 0 | 0 to 1 | Metalness. |
| `normalmap_texture` | none | | Normal map. |
| `height_texture`, `displace_in`, `displace_out` | none, 0.05, 0 | 0 to 65504 | Height map and displacement depth. See [SCCR displacement](#sccr-displacement). |
| `emissive_mask_texture`, `emissive_color_constant`, `emissive_intensity`, `enable_emission` | none, (1, 0.1, 0.1), 40, off | | Emission. |
| `anisotropy` | 0 | 0 to 1 | Stretched highlights, with `tangent_texture`. |
| `enable_thin_film`, `thin_film_thickness_constant`, `thin_film_thickness_from_albedo_alpha` | off, 200 | | Thin-film interference. |
| `use_legacy_alpha_state`, `blend_enabled`, `blend_type`, `alpha_test_type`, `alpha_test_reference_value` | on, off | | Alpha state. With `use_legacy_alpha_state` on, the material takes the game's alpha state. |
| `sprite_sheet_rows`, `sprite_sheet_cols`, `sprite_sheet_fps` | 0 | 0 to 255 | Sprite sheet animation. |
| `filter_mode`, `wrap_mode_u`, `wrap_mode_v` | linear, repeat | | Sampler state. |

The subsurface inputs (`subsurface_*`) and the DLSS control mask inputs (`enable_dlss_control_mask`,
`dlss_control_mask_*`) are in the same table.

For performance advice on alpha, texture sizes and height maps, see the
[D3D9 performance guide](../../docs/D3D9-Performance.md#5-authoring-content).

## What Remix Plus adds

### Texture transforms

Opaque and translucent materials can scale, mirror, rotate, offset and scroll all of their textures with
`texture_scale`, `texture_offset`, `texture_rotation`, `texture_scroll_rate` and `texture_scroll_angle`. The names
are upstream's, so mods made for upstream work. The inputs are in the `AperturePBR_Opacity` and
`AperturePBR_Translucent` MDLs. A scrolling surface gets no opacity micromap. Baked terrain, eyes, sky, animated water,
ray portals and view-normal texgen ignore the transform. Full reference:
[Texture transforms](../../documentation/TextureTransforms.md).

### Emissive-only sprite animation

`enable_emission_animated_only` (opaque and translucent, default off) plays the sprite sheet on the emissive texture
only. The other textures keep the whole UV range, so a screen or sign can animate its glow over a static surface.

### Albedo tint

`albedo_tint` (opaque, default (1, 1, 1), range 0 to 16) multiplies the sampled albedo texture, in gamma space. It lets
differently tinted materials share one untinted texture. It applies only to a material with an albedo texture, and only
while `rtx.hostImport.enableMaterialAlbedoTint` is on (the default).

### Smoothness maps and metalness from a specular map

Content from engines that store gloss or smoothness instead of roughness can use its maps unchanged:

- `roughness_encoding` (opaque, default 0) says how the roughness texture stores its value: 0 as roughness, 2 as
  smoothness in the red channel, 3 as smoothness in the green channel (roughness = 1 - smoothness). With a smoothness
  map, `reflection_roughness_constant` becomes the lowest roughness the map can give.
- `specular_metal_strength` (default 0, off) derives a per-pixel metalness from the red channel of a
  smoothness-in-green map, read as a specular level. `specular_metal_params` sets the ramp: the specular level where
  metalness starts, where it is full, and the albedo luminance where it fades out (default (0.35, 0.65, 1), 1 meaning
  never). `specular_metal_tint` weights the specular level by channel. `rtx.enableSpecularMetal` (on by default) turns
  the derivation off for comparison.

These inputs are read from USD, but they are not in the MDL files, so NVIDIA's RTX Remix Toolkit does not show them.
They were added for the Remix API's spec/gloss material struct (`remixapi_MaterialInfoOpaqueSpecGlossEXT`).

### Grazing reflection follows the material's F0

By default every non-metal reflects its surroundings fully at grazing angles, whatever its F0, so a dark rough ground
gets a grey sky sheen even when the material has almost no specular. With
`rtx.opaqueMaterial.grazingFollowsBaseReflectivity` on (default off; **Rendering** tab, **Host Integration (API)**,
**Grazing Reflection Follows Material F0**), the grazing reflectance is the material's F0 divided by 0.039, capped at
1: unchanged at the standard F0 of 0.04 and above, proportionally less below, none at zero. It is a runtime option,
not a material input, so it belongs in a game's `rtx.conf`. Keep `rtx.legacyMaterial.fresnelGrazing` at 1 with it
on, since both multiply.

A per-material dielectric F0 (a specular level other than 0.04) is available only through the energy-conserving
BSDF's `specular_ior`, `specular_weight` and `specular_color` (below).

### Clear coat and pearlescent tint

An opaque material can have a [clear coat and a pearlescent tint](../../documentation/ClearCoatMaterial.md#from-usd):
`clear_coat_weight`, `clear_coat_roughness`, `pearlescent_color`, `pearlescent_weight` and `pearlescent_exponent`.
They work with the legacy BSDF and with the energy-conserving BSDF.

### Energy-conserving BSDF and OpenPBR inputs

`inputs:bsdf_model = 1` opts a material in to the energy-conserving opaque BSDF, which follows OpenPBR Surface: rough
metals keep their brightness, and the diffuse gets only the light the specular does not reflect. It takes effect while
`rtx.opaqueMaterial.energyConservingBsdf.mode` is 1 (opt-in materials only) or 2 (all opaque materials); the default,
0, keeps the legacy BSDF. Opted-in materials can also set a specular weight, colour and IOR, a diffuse roughness, the
coat's colour, IOR, darkening and per-pixel weight, a fuzz (sheen) layer for cloth and dust, and a thin-film IOR. Every
input, with types, ranges, defaults and costs: [Using the energy-conserving BSDF](../../documentation/EnergyConservingBsdfGuide.md).

### Detail layers on a second UV set

An opaque material can add a [detail normal map and a masked layer](../../documentation/SecondaryTexcoordLayers.md#from-usd)
read with the mesh's second UV set, `primvars:st1`: `detail_normal_texture`, `detail_normal_strength`,
`detail_normal_texcoord_scale`, `layer_mask_texture`, `layer_mask_channel`, `layer_mask_strength`, `layer_albedo`,
`layer_roughness`, `layer_metallic`, `layer_texcoord_scale`, and the vertex colour weights `detail_normal_vertex_weight`,
`detail_normal_vertex_weight_channel`, `layer_mask_vertex_threshold`, `layer_mask_vertex_threshold_channel` and
`layer_mask_edge_width`. Name the mesh's first UV set `st`: a mesh with Blender's `UVMap` and an `st1` reads `st1` as its
first set.

### SCCR displacement

Height-mapped materials (`height_texture` with `displace_in` or `displace_out` above 0) use SCCR relief displacement,
the default `rtx.displacement.mode` (3). It builds cone maps from the height maps at load time and gives deep, stable
relief with correct depth and motion vectors. Shell tracing (`rtx.displacement.shell.enable`, off by default) keeps
deep relief from sliding across triangle edges. A material's depth is a ratio of one texture repeat, as in the other
displacement modes, so the same `displace_in` gives the same relief in every mode
([Depth across modes](../../documentation/SccrDisplacement.md#depth-across-modes)). `rtx.displacement.enableWorldUnitDepth`
(off by default) brings back the older world-unit depths, which apply when `rtx.displacement.referenceWorldUnitsPerUv`
(256 by default) matches the game's texture density; the **SCCR World Depth Scale** debug view helps set it. Square, power-of-two height maps of at most 4096 texels get cone maps
([D3D9 performance guide](../../docs/D3D9-Performance.md#height-maps)). How it works:
[SCCR displacement](../../documentation/SccrDisplacement.md).

## Checking a material

The material inputs a mod authors take effect when the mod reloads: see
[Hot reload](captures-and-replacements.md#hot-reload) for when that happens and the switches for comparing with the
game's own assets.
