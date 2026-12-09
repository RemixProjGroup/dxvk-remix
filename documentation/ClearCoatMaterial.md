# Clear coat and pearlescent materials

An opaque material, from the Remix API or from USD, can have a clear coat, a second specular lobe over the base material, and a pearlescent
tint that shifts the albedo with the view angle. Together they describe layered materials such as lacquered or coated
surfaces: varnished wood, glazed ceramics, coated plastics, or automotive and other lacquered finishes over a coloured or
metallic base, with or without a colour flip.

## Using it

Chain `remixapi_MaterialInfoOpaqueClearCoatEXT` next to `remixapi_MaterialInfoOpaqueEXT`.

| Field | Meaning |
| --- | --- |
| `clearCoatWeight` | 0 to 1. The coat's coverage. 0 disables the coat. |
| `clearCoatRoughness` | 0 to 1. The coat's perceptual roughness. Lacquer is about 0.02 to 0.1. |
| `pearlescentColor` | Gamma-encoded colour the albedo turns to at grazing angles. |
| `pearlescentWeight` | 0 to 1. How far the albedo turns to `pearlescentColor` at grazing angles. 0 disables the tint. |
| `pearlescentExponent` | 0.1 to 32. The falloff from normal incidence to grazing. Higher values keep the tint nearer the silhouette. 0 is read as 3. |

The coat has an index of refraction of 1.5, so it reflects 4% at normal incidence and all light at grazing angles. It is
read with the same shading normal as the base, so normal maps and detail normals perturb the coat too.

Check the named export `remixapi_GetClearCoatMaterialVersion` (currently 1) before chaining the struct. A runtime that
predates it ignores it and renders the base material alone.

### Example

```c
// A pearlescent lacquer: the base albedo is the colour at normal incidence, and the pearl colour shows at grazing angles.
remixapi_MaterialInfoOpaqueClearCoatEXT coat = { REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT };
coat.clearCoatWeight = 1.f;
coat.clearCoatRoughness = 0.04f;
coat.pearlescentColor = (remixapi_Float3D) { 0.2f, 0.35f, 0.8f };
coat.pearlescentWeight = 0.6f;
coat.pearlescentExponent = 2.f;
coat.pNext = opaque.pNext;
opaque.pNext = &coat;
```

### From USD

An opaque material in a USD mod (an `AperturePBR_Opacity` shader) takes the same values as inputs on its shader:

| Input | Type | Default |
| --- | --- | --- |
| `inputs:clear_coat_weight` | `float` | 0 (no coat) |
| `inputs:clear_coat_roughness` | `float` | 0.05 |
| `inputs:pearlescent_color` | `color3f` | (0, 0, 0) |
| `inputs:pearlescent_weight` | `float` | 0 (no tint) |
| `inputs:pearlescent_exponent` | `float` | 3 |

The ranges are those of the table above, and a value outside them is clamped. An input the shader does not author keeps
its default, so a material with none of them renders as before. Translucent and portal materials ignore the inputs.

```
def Shader "Shader"
{
    uniform token info:implementationSource = "sourceAsset"
    uniform asset info:mdl:sourceAsset = @AperturePBR_Opacity.mdl@
    uniform token info:mdl:sourceAsset:subIdentifier = "AperturePBR_Opacity"
    float inputs:clear_coat_weight = 1
    float inputs:clear_coat_roughness = 0.04
    color3f inputs:pearlescent_color = (0.2, 0.35, 0.8)
    float inputs:pearlescent_weight = 0.6
    float inputs:pearlescent_exponent = 2
}
```

`AperturePBR_Opacity.mdl` does not declare these inputs, so other MDL renderers ignore them.

## How it works

### Data

The coat and the tint live in the material's surface material extension entry (the `SubsurfaceMaterial` layout), words
26-29, flagged `SURFACE_MATERIAL_EXTENSION_FLAG_CLEAR_COAT` and `SURFACE_MATERIAL_EXTENSION_FLAG_GRAZING_TINT`, next to
the layers of [SecondaryTexcoordLayers.md](SecondaryTexcoordLayers.md). A material without them reads no extra data, and
its hash, asset key and image do not change: every clear coat path is a branch on a coat weight that is exactly 0 for
such a material.

### Pearlescent tint

`opaqueSurfaceMaterialInteractionCreate` blends the linear albedo towards the tint colour by
`weight * (1 - n.v)^exponent`, with the final shading normal and the ray's view direction, before the albedo and the
base reflectivity are derived from it. The tint is therefore part of the albedo every later pass reads, including the
G-buffer and the denoisers.

### Clear coat lobe

`OpaqueSurfaceMaterialInteraction` carries the coat in two packed words, `coatData0` (weight byte, perceptual
roughness byte, coat colour red and green) and `coatData1` (colour blue, IOR byte, darkening byte), and
`OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS` in its flags. This coat reads only the weight and the roughness,
both rounded through float16 as the polymorphic interaction always stored them; the GGX roughness is the square of the
perceptual one. Under the energy-conserving BSDF (`rtx.opaqueMaterial.energyConservingBsdf.mode` 2, or 1 for a material that opts in)
the same words feed the OpenPBR coat instead, which also uses the colour, IOR and darkening (USD inputs, or
`remixapi_MaterialInfoOpenPbrEXT` chained next to `remixapi_MaterialInfoOpaqueClearCoatEXT`); see
[EnergyConservingBsdf.md](EnergyConservingBsdf.md#coat). With
`Fc(x) = 0.04 + 0.96 (1 - x)^5`:

- Evaluation adds the coat's GGX lobe, `weight * Fc(v.h) * D * V * n.l`, to the specular weight, and multiplies the base
  lobes (diffuse and specular reflection) by `(1 - weight * Fc(n.v)) * (1 - weight * Fc(n.l))`, the light that crosses
  the coat on the way in and out.
- Sampling picks the specular lobe as before, from an albedo estimate that now holds the coat, and then picks the coat
  with probability `q = weight * Fc(n.v) / (weight * Fc(n.v) + (1 - weight * Fc(n.v)) * lum(F_base(n.v)))`. The coat
  sample is a bounded VNDF sample of the coat's GGX. Each choice divides its throughput by its probability, so the
  estimate stays unbiased. The returned solid angle PDF is that of the chosen GGX lobe, as for the other lobes.
- `opaqueSurfaceMaterialInteractionCalcSolidAnglePdf`, used for MIS against light samples, mixes the two GGX PDFs by `q`.
- The approximate weight used for light selection adds the coat with the same approximations as the base specular.
- Reflection PSR is skipped for coated materials, because it follows only one specular lobe. The OpenPBR coat has its
  own PSR rules ([EnergyConservingBsdf.md](EnergyConservingBsdf.md#coat-and-psr)).

All lighting paths go through these functions: direct lighting and its RTXDI resampling, indirect sampling, ReSTIR GI,
NEE caching and NRC.

The coat code is compiled only into kernels with `OPAQUE_MATERIAL_BSDF_LAYERS`. The default kernels have a `layers`
twin with the code, and the runtime binds the twins from the first frame after a coated material is created
([ShaderVariants.md](../docs/ShaderVariants.md#the-layers-twins)). Until then the kernels without the coat code run.

### G-buffer

The G-buffer has no room for the coat, so it stores only the flag (bit 5 of the material flags in data0). Passes that
decode a pixel from the G-buffer (`polymorphicSurfaceMaterialInteractionReadFromGBuffer`, `RAB_GetGBufferSurface`)
read the coat from the pixel's surface material through `SharedSurfaceIndex` when the flag is set. The polymorphic
interaction carries `coatData0` in `idata0` and `coatData1` in `i32data2` (the latter exists only in kernels with
`OPAQUE_MATERIAL_BSDF_LAYERS`).
Under the energy-conserving BSDF a coat whose weight varies per pixel (a coat-weight texture or a roughness ramp,
[EnergyConservingBsdf.md](EnergyConservingBsdf.md#coat-weight-sources)) cannot be fetched again from the material, so
the G-buffer keeps each coated pixel's weight in the layer images, and those reads take it from there.

### Denoising

The coat's reflection is specular, so it is integrated into the specular signals and demodulated by the specular albedo.
The roughness written for the denoisers and DLSS-RR (the virtual normal and roughness textures) blends from the base
roughness to the coat roughness by the coat weight (by the coat's energy share for the OpenPBR coat), so a glossy coat over a rough base keeps sharp reflections. The
specular albedo the demodulation divides by is derived from that roughness, and the composite remodulates with the same
value, so the result is consistent. For the OpenPBR coat the guide also holds the coat's own reflectance
([EnergyConservingBsdf.md](EnergyConservingBsdf.md#coat)).
