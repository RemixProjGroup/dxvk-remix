# Using the energy-conserving BSDF

This page is for mod authors and plugin authors. It says how to turn the energy-conserving opaque BSDF on, how a
material opts in, which inputs a material can set, what it costs and what it does not do yet. How the BSDF works is in
[EnergyConservingBsdf.md](EnergyConservingBsdf.md).

## What it does

The energy-conserving BSDF is an optional replacement for the legacy opaque BSDF. It uses the same material data, and
it follows the OpenPBR Surface model:

- Rough metals keep their brightness: the light a rough specular lobe loses between microfacets is added back.
- The diffuse lobe gets only the light the specular lobe does not reflect, so no material reflects more light than it
  receives.
- Materials can add OpenPBR inputs: a specular weight, colour and IOR, a diffuse roughness, a coat with colour, IOR,
  darkening and a per-pixel weight, a fuzz (sheen) layer for cloth and dust, a thin-film IOR, and a metal tint toward
  grazing angles.

Standard materials change little. The energy-conserving BSDF is the default for every opaque material (mode 2); mode 0
restores the legacy BSDF.

## The modes

`rtx.opaqueMaterial.energyConservingBsdf.mode`, in the developer menu under **Rendering > Host Integration (API) >
Energy-Conserving BSDF**:

| Value | Menu name | Which opaque materials use the energy-conserving BSDF |
| :-- | :-- | :-- |
| 0 | Legacy | None. Materials render as on earlier builds, and their OpenPBR inputs are ignored. |
| 1 | Opt-in Materials Only | Only materials that opt in (below). Every other material stays legacy. |
| 2 | All opaque materials | Every opaque material, with or without OpenPBR inputs. The default. |

Mode 2 is the default, so every opaque material gets the energy-conserving BSDF. A project that wants the earlier look
sets mode 0 in its `rtx.conf`, and one that wants it only on materials that opt in sets mode 1. Changing the mode at runtime rebuilds the materials, so the change shows
at once.

Two more options apply while the mode is not Legacy:

- `rtx.opaqueMaterial.energyConservingBsdf.diffuseRoughnessScale` (0 to 1, default 0, **Energy-Conserving BSDF
  Diffuse Roughness**): the diffuse roughness of materials that do not set `base_diffuse_roughness`, as a fraction of
  their specular roughness. 0 is Lambert diffuse.
- `rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr` (default off, **OpenPBR Coat Split PSR**): sharper
  mirror reflections on coats over a rough base, such as wet ground or clear lacquer
  ([Split coat PSR](EnergyConservingBsdf.md#split-coat-psr)).

Translucent and portal materials are not affected by any mode.

## Opting a material in

From USD, set `bsdf_model` to 1 on the material's `AperturePBR_Opacity` shader:

```
def Shader "Shader"
{
    uniform token info:implementationSource = "sourceAsset"
    uniform asset info:mdl:sourceAsset = @AperturePBR_Opacity.mdl@
    uniform token info:mdl:sourceAsset:subIdentifier = "AperturePBR_Opacity"
    int inputs:bsdf_model = 1
    color3f inputs:diffuse_color_constant = (0.05, 0.05, 0.3)
    float inputs:reflection_roughness_constant = 0.6
    float inputs:clear_coat_weight = 1
    float inputs:clear_coat_roughness = 0.03
    float inputs:fuzz_weight = 0
}
```

From the Remix API, chain `remixapi_MaterialInfoOpenPbrEXT` with `REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF` (below).

A material that does not opt in can still carry OpenPBR inputs. They take effect under mode 2 only.

## USD inputs

All inputs go on `AperturePBR_Opacity`. They apply only where the energy-conserving BSDF shades the material (an
opted-in material under mode 1, any opaque material under mode 2). The legacy BSDF ignores them, except the clear coat
weight and roughness, which both BSDFs use. A value outside its range is clamped. An input left at its default does not
change the material's hash, so existing materials keep their keys.

| Input | Type | Range | Default | What it does |
| :-- | :-- | :-- | :-- | :-- |
| `bsdf_model` | `int` | 0 to 1 | 0 | 1 opts the material in. |
| `specular_weight` | `float` | 0 to 1 | 1 | Scales the non-metal specular reflection. |
| `specular_color` | `color3f` | 0 to 1 | (1, 1, 1) | Tints the non-metal specular reflection. On a material that can be metal, a colour other than white also tints its metal reflection toward grazing angles (the F82 tint), as gold and copper do. |
| `specular_ior` | `float` | 1 to 3 | 1.5 | The non-metal IOR. 1.5 gives the standard reflectance of 4 percent at normal incidence. |
| `base_diffuse_roughness` | `float` | 0 to 1 | 0 | The roughness of the diffuse lobe. 0 is Lambert. Higher values flatten rough surfaces toward the light (dry clay, concrete, the moon). |
| `clear_coat_weight` | `float` | 0 to 1 | 0 | The coat's presence. 0 is no coat. |
| `clear_coat_roughness` | `float` | 0 to 1 | 0.05 | The coat's perceptual roughness. |
| `clear_coat_color` | `color3f` | 0 to 1 | (1, 1, 1) | Tints the light that passes through the coat, as a coloured varnish does. |
| `clear_coat_ior` | `float` | 1 to 3 | 1.5 | The coat's IOR. A higher IOR gives a stronger coat reflection. |
| `clear_coat_darkening` | `float` | 0 to 1 | 0 | How much light bouncing inside the coat darkens and saturates the base. 1 is physically based, 0 keeps the base colour. |
| `clear_coat_weight_texture` | asset | | none | A texture whose channel multiplies the coat weight per pixel, for worn or partly coated surfaces. Read as linear data. |
| `clear_coat_weight_texture_channel` | `int` | 0 to 3 | 0 | The channel of that texture: 0 R, 1 G, 2 B, 3 A. |
| `clear_coat_roughness_ramp_min`, `clear_coat_roughness_ramp_max` | `float` | 0 to 1 | 0, 0 | Removes the coat where the base is rough: full coat at a base roughness of min or less, none at max or more. Off while min is not below max. |
| `fuzz_weight` | `float` | 0 to 1 | 0 | The presence of a fuzz (sheen) layer over the coat and the base, for cloth, velvet, felt and dust. 0 is no fuzz. |
| `fuzz_color` | `color3f` | 0 to 1 | (1, 1, 1) | The colour of the sheen, linear. |
| `fuzz_roughness` | `float` | 0 to 1 | 0.5 | Low values give a thin rim at grazing angles, high values a broad sheen. |
| `thin_film_ior` | `float` | 1 to 3 | 1.5 | The IOR of the material's thin film (`enable_thin_film`, `thin_film_thickness_constant`). A film whose IOR matches the base shows no colour, so set it (for example 2.0) for a visible film on a non-metal. |

The pearlescent inputs (`pearlescent_color`, `pearlescent_weight`, `pearlescent_exponent`) work with both BSDFs; see
[ClearCoatMaterial.md](ClearCoatMaterial.md#from-usd).

Values are stored with 8-bit precision (the IORs over their 1 to 3 range), so very small differences between two
materials do not show.

The MDL `AperturePBR_Opacity.mdl` declares these inputs without using them, so other renderers and the RTX Remix
Toolkit's viewport ignore them. A thin-opaque material with a subsurface measurement distance of 0.05 or less, such
as a leaf card, gets thin-walled transmission under the energy-conserving BSDF
([FoliageSystem.md](FoliageSystem.md#thin-walled-transmission)).

## Remix API (1.12)

Plugin authors chain `remixapi_MaterialInfoOpenPbrEXT` (sType `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT`,
`0x4E56100A`, added in Remix API 1.12) on an opaque material. The full definition is in
[RemixApi.md](../docs/RemixApi.md#openpbr-material-parameters-112). Each field matches a USD input above:

| Field | USD input | Read when |
| :-- | :-- | :-- |
| `flags & REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF` | `bsdf_model` | always |
| `diffuseRoughness` | `base_diffuse_roughness` | always |
| `specularWeight`, `specularColor`, `specularIor` | `specular_*` | `REMIXAPI_OPEN_PBR_FLAG_SPECULAR` |
| `coatColor`, `coatIor`, `coatDarkening`, `coatWeightTexture`, `coatWeightTextureChannel`, `coatRoughnessRampMin`, `coatRoughnessRampMax` | `clear_coat_*` | `REMIXAPI_OPEN_PBR_FLAG_COAT` |
| `fuzzWeight`, `fuzzColor`, `fuzzRoughness` | `fuzz_*` | `REMIXAPI_OPEN_PBR_FLAG_FUZZ` |
| `thinFilmIor` | `thin_film_ior` | always; 0 means 1.5 |

A field group whose flag is clear takes the defaults. The coat's weight and roughness come from
`remixapi_MaterialInfoOpaqueClearCoatEXT`, so a coated material chains both structs. `coatWeightTexture` is the hash of
a texture made with `CreateTexture`. A zero-initialised struct with only `REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF` set is a
plain opt-in.

A velvet with a lacquered trim, from C:

```c
remixapi_MaterialInfoOpaqueEXT opaque = { REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT };
opaque.albedoConstant = (remixapi_Float3D) { 0.05f, 0.02f, 0.02f };
opaque.roughnessConstant = 0.7f;
opaque.opacityConstant = 1.f;

remixapi_MaterialInfoOpaqueClearCoatEXT coat = { REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT };
coat.clearCoatWeight = 1.f;
coat.clearCoatRoughness = 0.03f;

remixapi_MaterialInfoOpenPbrEXT openPbr = { REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT };
openPbr.bodySize = sizeof(openPbr) - offsetof(remixapi_MaterialInfoOpenPbrEXT, bodySize);
openPbr.revision = 1;
openPbr.flags = REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF | REMIXAPI_OPEN_PBR_FLAG_COAT | REMIXAPI_OPEN_PBR_FLAG_FUZZ;
openPbr.coatColor = (remixapi_Float3D) { 1.f, 1.f, 1.f };
openPbr.coatIor = 1.5f;
openPbr.coatWeightTexture = trimMaskHash;  // R = 1 where the trim is lacquered
openPbr.coatWeightTextureChannel = 0;
openPbr.fuzzWeight = 1.f;
openPbr.fuzzColor = (remixapi_Float3D) { 0.9f, 0.6f, 0.6f };
openPbr.fuzzRoughness = 0.4f;

openPbr.pNext = opaque.pNext;
coat.pNext = &openPbr;
opaque.pNext = &coat;
// info.pNext = &opaque; then CreateMaterial(&info, &handle).
```

Checking support: `QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT)`
writes revision 1 on a runtime that reads the struct. A runtime that does not know it ignores it, so a plugin can
chain it unconditionally. The bridge forwards it unchanged. A plugin still has to ship or recommend mode 1 for its
opted-in materials to show.

## Performance

The new shader code is in separate copies of the affected shaders, the `layers` twins
([ShaderVariants.md](../docs/ShaderVariants.md#the-layers-twins)):

- **No cost until a scene needs it.** With the mode at Legacy and no coated material, or with no opted-in material
  under mode 1, the runtime runs the same shaders as without this feature.
- **The first layered material switches the twins on for the session.** A clear coat, an opted-in material with
  OpenPBR inputs, or (outside Legacy) a thin-film or thin-opaque material switches the passes to the twins. They stay
  on until the game exits. The twins are larger, so path tracing costs a little more while they run: about 0.02 to
  0.06 ms in a small test scene at 1080p (1 to 4 percent).
- **First use.** The twins are not compiled ahead of time. The first frame that needs them compiles the ones it
  uses, which can pause that frame. The pause is longest on the first run after a driver or runtime update, when the
  shader caches are empty; later sessions load the twins from the caches.
- **Per-pixel coat weight and metal tint.** A material with a coat-weight texture, a roughness ramp or a metal tint
  adds two RGBA8 screen-sized images (8 bytes per pixel), from the first such material on.
- **Split coat PSR** adds one 8-byte-per-pixel image while it is on, and extra PSR rays on the coated pixels it
  splits.
- **Mode 2** without OpenPBR inputs or coats runs the same shaders as Legacy, with the new BSDF switched on by a
  constant. It has not been timed on its own.

## Known limits

- Under mode 1, the denoisers' specular guide uses the legacy estimate for opted-in pixels, and RTXDI weighs their
  diffuse as Lambert. The image's brightness is not affected, but denoising can differ slightly from mode 2.
- The fuzz uses the base's shading normal, and it never takes mirror (PSR) reflections.
- The thin film is evaluated for direct light and primary reflections only. Indirect bounces see the base without the
  film, as with the legacy film.
- A coat over a rough base takes no mirror (PSR) reflections unless split coat PSR is on. The G-buffer pass with inline
  PSR (used with the neural radiance cache) does not split.
- `rtx.apiRecord` does not record `remixapi_MaterialInfoOpenPbrEXT`.
- Wetness is not part of this BSDF.
