# Energy-conserving opaque BSDF

`rtx.opaqueMaterial.energyConservingBsdf.mode` switches the opaque material from the legacy BSDF to an energy-conserving one. It uses the same material data. This page describes how it works.

## What changes

The legacy opaque BSDF has a single-scattering GGX specular lobe (height-correlated Smith, Schlick Fresnel with the material's f90) and Hammon's GGX diffuse approximation. It has two energy errors:

- The specular lobe loses the light that scatters more than once between microfacets. A white metal at perceptual roughness 1 keeps only 31 to 64 percent of the light, depending on the view angle.
- The diffuse lobe assumes an F0 of about 0.02 and ignores the material's real F0 and f90. A white non-metal reflects 4 to 10 percent more light than it receives at F0 0.04, and up to 86 percent more at F0 0.86.

The energy-conserving BSDF fixes both:

- **Specular multiple scattering.** The single-scattering lobe is multiplied by `1 + F_avg * (1 - E) / E` (Turquin 2019), where `E` is the directional albedo of a white lobe for the view angle and roughness, and `F_avg = F0 + (f90 - F0) / 21` is the hemispherical average of Schlick's Fresnel with the material's f90. Sampled reflections, light evaluation and the lobe's PDF use the same lobe, so only the weight changes.
- **Coupled diffuse.** The diffuse lobe is the energy-preserving Oren-Nayar model (EON, Portsmouth and others 2025, the base diffuse of OpenPBR 1.1), multiplied by `1 - E_spec`, where `E_spec` is the directional albedo of the compensated specular lobe with the material's F0 and f90. The diffuse gets exactly the light the specular lobe does not reflect, so a white material returns 1. The diffuse roughness is `rtx.opaqueMaterial.energyConservingBsdf.diffuseRoughnessScale` times the perceptual specular roughness. At 0 (the default) EON is Lambert.
- **Lobe choice.** The diffuse and specular lobe probabilities use the lobes' directional albedos instead of the Fresnel term at the view angle.
- **Denoiser guide.** The specular albedo given to demodulation, NRD and DLSS-RR is `E_spec` from the same table instead of the Ray Tracing Gems fit. Demodulation and remodulation read the same value, so this changes how the denoisers separate texture from lighting, not the image's energy.

`1 - E_spec` uses the view direction only, so the diffuse lobe is not reciprocal. OpenPBR accepts this. ReSTIR, NEE and the light sampling evaluate the BSDF in one direction only.

The F0 each path uses stays as in the legacy BSDF: sampled reflections use the sampled base reflectivity (capped for materials whose dielectric specular is for highlights only), light evaluation uses the full one. The diffuse lobe on each path is scaled by the specular energy of that path's F0 and f90. Every lookup goes through `bsdfCalcSpecularEnergy` (`shaders/rtx/utility/bsdf_energy.slangh`), the denoiser guide included.

Specular occlusion multiplies F0 before this, so the occluded specular energy goes to the diffuse lobe, but only as far as `E_spec` drops. The table form is `F0 * A + f90 * B`, and toward grazing angles `B` carries most of the lobe. f90 follows F0 only below the standard F0 of 0.04 (with `rtx.opaqueMaterial.grazingFollowsBaseReflectivity`). An occluded material whose F0 stays at 0.04 or above keeps f90 = 1, so at grazing angles its specular energy hardly drops and its diffuse lobe gains almost nothing. The G-buffer holds only the occluded F0, so the occlusion cannot be separated out again later.

Unchanged: the opacity and thin-surface transmission lobes, PSR (a mirror has a compensation factor of 1), the approximate weight used for light selection, thin-film Fresnel (it replaces the Fresnel term inside the compensated lobe), and translucent materials.

The modes are 0, Legacy (off, the default), 1, Opt-in materials only, and 2, All opaque materials. Changing the mode rebuilds the materials and re-translates every draw, because it decides which materials carry their OpenPBR inputs (below).

A clear coat (`documentation/ClearCoatMaterial.md`) is dev's clear coat where the legacy BSDF shades the material, and the OpenPBR coat (below) where the energy-conserving BSDF shades it.

## Per-material opt-in and OpenPBR inputs

A material opts in with the USD input `inputs:bsdf_model = 1` on `AperturePBR_Opacity`. With Opt-in materials only, those materials use the energy-conserving BSDF and all others stay legacy.

Its OpenPBR inputs apply only where the energy-conserving BSDF shades it (opted in under mode 1, or any material under mode 2); the legacy BSDF never sees them:

- `specular_weight`, `specular_color`, `specular_ior`: the dielectric F0 becomes `weight * color * ((ior - 1) / (ior + 1))^2`, folded in when the material is built, as dielectric specular is. The defaults (1, white, 1.5) give 0.04. A material that also has a dielectric F0 of its own (`remixapi_MaterialInfoDielectricSpecularEXT`) keeps that F0 in place of the IOR's, and weight and colour scale it.
- `base_diffuse_roughness`: the EON diffuse roughness (0 = Lambert), 8 bits, instead of `diffuseRoughnessScale` times the specular roughness.

The MDL `AperturePBR_Opacity` declares the inputs (`anno::unused`), so other runtimes ignore them. Materials without them keep their material keys: the inputs enter a material's hash only with a non-default value.

The BSDF entry carries the opt-in (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR`) and the diffuse roughness (B word 31, low byte; `documentation/SurfaceMaterialExtension.md`); the interaction flag bit 4 (`OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_OPEN_PBR`) carries the opt-in through the G-buffer. The G-buffer has no room for the diffuse roughness, so passes that read a primary surface from it fetch it from the material's BSDF entry for flagged pixels only.

The opt-in code is in the `layers` kernels only (`docs/ShaderVariants.md`): the first material with OpenPBR inputs that the mode lets the new BSDF shade selects them, as a clear coat does, so scenes without such materials run the same kernels as before.

Limits: in mode 1 the denoiser's specular albedo guide stays the legacy fit for opted-in pixels (demodulation has no per-pixel flag; the image's energy is unaffected), and the RTXDI target function uses Lambert for them.

## Coat

Where the energy-conserving BSDF shades a material with a clear coat (`clear_coat_weight` in USD, or `remixapi_MaterialInfoOpaqueClearCoatEXT`), the coat is OpenPBR's coat, layered by albedo scaling:

- **Coat lobe.** A dielectric GGX lobe with the coat's perceptual roughness, Schlick Fresnel with f90 = 1 and the F0 of its IOR, the multiple-scattering factor of the energy table, and the coat weight. It is a lobe of its own (`opaqueLobeTypeCoatReflection`), sampled with bounded visible-normal sampling and picked by its directional albedo; it goes to the specular signal.
- **Base under the coat.** Every base lobe (diffuse, specular, diffuse transmission) and the emission are multiplied by `(1 - w E_coat(v)) * mix(1, coat_color, w)`: what the coat does not reflect toward the view, tinted by the coat colour. This replaces the legacy coat's two-sided `(1 - w Fc(n.v)) (1 - w Fc(n.l))`.
- **The coat changes the base.** The base's dielectric F0 is scaled for OpenPBR's blended IOR ratio `mix(n_b, max(n_b / n_c, n_c / n_b), w)` (a coat with the base's IOR removes the base's dielectric reflection), and its f90 follows it. The base's perceptual roughness becomes `mix(r, min(1, (r^4 + 2 r_c^4)^(1/4)), w)`. Coat darkening multiplies the diffuse albedo by `mix(1, (1 - K) / (1 - a K), w * darkening)`, with `K` the coat's internal reflectance. All three are applied when the material is created, so the G-buffer holds the coated base.
- **Light selection and PSR.** The approximate weight of light selection and the RTXDI target function include the coat. Reflection PSR merges a mirror coat with a mirror base into one dirac whose throughput is the sum of both lobes ("Coat and PSR" below). The denoiser roughness guide blends from the base's roughness to the coat's by the coat's share of the specular energy. The specular albedo guide that demodulation divides by (and the composite multiplies back) is `base x (1 - w E_coat) x mix(1, coat colour, w) + w E_coat` for a pixel with the OpenPBR coat, so a mirror coat's reflection is not divided by the base's small specular albedo; it is computed in the `layers` twin of demodulation from the integration surface's material and the layer image's per-pixel weight. The legacy coat keeps dev's guide.

Inputs, on `AperturePBR_Opacity` (MDL `anno::unused`, hashed only when set):

| USD input | Default | |
|---|---|---|
| `clear_coat_weight`, `clear_coat_roughness` | 0, 0.05 | The coat itself (also `remixapi_MaterialInfoOpaqueClearCoatEXT`), used by both BSDFs |
| `clear_coat_color` | white | Tints the light that crosses the coat |
| `clear_coat_ior` | 1.5 | The coat's IOR (stored as `(ior - 1) / 2` in 8 bits) |
| `clear_coat_darkening` | 0 | OpenPBR `coat_darkening` |
| `clear_coat_weight_texture`, `clear_coat_weight_texture_channel` | none, 0 | A channel (0 to 3: R, G, B, A) of this texture multiplies the coat weight per pixel ("Coat weight sources") |
| `clear_coat_roughness_ramp_min`, `clear_coat_roughness_ramp_max` | 0, 0 | A ramp over the base roughness that multiplies the coat weight ("Coat weight sources"); off while min is not below max |

The defaults are the legacy coat's IOR and no darkening, not OpenPBR's 1.6 and 1, so a coat from dev's struct alone and one from `clear_coat_weight` alone look the same. The colour, IOR and darkening reach the shader only where the energy-conserving BSDF shades the material and one of them differs from its default: the BSDF entry then carries them (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT`, B words 2-5; `documentation/SurfaceMaterialExtension.md`). Otherwise the shader uses the defaults, and the coat needs no BSDF entry. The legacy coat ignores them.

The coat's weight and roughness stay in entry A's word 26, as dev's coat stores them. The interaction carries the coat in `coatData0` and `coatData1` (the B word layout), and the legacy coat reads its weight and GGX roughness from the same bytes, rounded through 16-bit floats as dev's interaction carried them. Interaction flag bit 5 (`OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS`) marks a coated pixel in the G-buffer, whose reads fetch the coat words from the material.

### Coat weight sources

Where the energy-conserving BSDF shades a coated material, its coat weight can vary per pixel. The weight is the material's (`clear_coat_weight`) times:

- **The coat-weight texture**, when the material has one: the channel `clear_coat_weight_texture_channel` of `clear_coat_weight_texture`, read with the material's sampler and texture coordinates (linear, not sRGB).
- **The roughness ramp**, when `clear_coat_roughness_ramp_min` is below `clear_coat_roughness_ramp_max`: 1 where the base's perceptual roughness (the material's own, texel or constant, before the global roughness scale and bias) is at or below min, 0 at or above max, a smoothstep between (`bsdf_coat_ramp.h`). Rough parts of a material then lose their coat, as worn or matte areas would.

The coat roughness stays the material's. The weight is rounded to 8 bits, as the material's own weight is.

These inputs reach the shader only where the energy-conserving BSDF shades the coat (mode "All opaque materials", or an opted-in material with "Opt-in materials only"): the BSDF entry carries them (B words 1, 8 and 9, flags `COAT_WEIGHT_TEXTURE` and `COAT_ROUGHNESS_RAMP`; `documentation/SurfaceMaterialExtension.md`). The legacy coat and the white material mode ignore them; the coat-weight texture is not even loaded then.

A per-pixel weight cannot be fetched again from the material where only the G-buffer is read (direct lighting, NEE, ReSTIR GI, RTXDI, PSR, demodulation). So the G-buffer keeps every coated pixel's weight and roughness in two RG8 images, "primary layers" and "secondary layers" (the secondary surface's, for PSR), and those reads take the weight from there for a material with these flags. The images exist from the first frame in which such a material is created, and are kept from then on; scenes without one allocate nothing. Only the `layers` kernels write or read them.


### Coat and PSR

Reflection PSR follows one mirror direction, so every lobe present must be a dirac along the shading normal. Under the energy-conserving BSDF a coated pixel takes reflection PSR when it has no diffuse lobe, no emission, and each present specular lobe (the base where its F0 reaches the threshold, the coat where its average reflectance `w * F_avg(ior)` does or it is a mirror) is a mirror. The attenuation is then `F_base * baseWeight + w * F_coat * ms_coat`, the sum of the two lobes' sampled throughputs for the mirror direction. The PSR prepare pass loads the coat words for flagged pixels, with the primary layer image's per-pixel weight where the material has coat weight sources; a flagged pixel without coat words takes no PSR. With the legacy BSDF a coated pixel takes no PSR, as on dev.

## Fuzz

OpenPBR's fuzz: a sheen layer of fibres over the coat and the base, for cloth, velvet, felt and dust. It is set with the USD inputs `fuzz_weight`, `fuzz_color` and `fuzz_roughness` on `AperturePBR_Opacity` (MDL `anno::unused`, hashed only when set), and applies only where the energy-conserving BSDF shades the material, like the other OpenPBR inputs: an opted-in material with the mode "Opt-in materials only", or any material with the mode "All opaque materials" (where a fuzz alone makes the material OpenPBR). `fuzz_weight` 0, the default, is no fuzz: the material is built as without the inputs. There is no global switch; the fuzz is opt-in per material, as the coat is.

| USD input | Default | |
|---|---|---|
| `fuzz_weight` | 0 | Presence of the fuzz; 0 is no fuzz |
| `fuzz_color` | white | Colour of the sheen, linear |
| `fuzz_roughness` | 0.5 | Low values give a thin rim at grazing angles, high values a broad sheen |

The model, for a view direction v:

- The lobe is OpenPBR 1.1's sheen [Zeltner, Burley and Chiang 2022, "Practical Multiple-Scattering Sheen Using Linearly Transformed Cosines"]: a clamped cosine transformed by a matrix that depends on n.v and the fuzz roughness, oriented in the plane of v and the normal, times the lobe's directional albedo E_fuzz(v). The albedo and the matrix coefficients use the rational fits of MaterialX's `mx_microfacet_sheen.glsl` (Apache License 2.0), OpenPBR's reference implementation, so no table is needed (`shaders/rtx/utility/bsdf_fuzz.slangh`). The roughness is clamped to [0.01, 1], the range of the fit. A transformed cosine integrates to exactly 1, so the lobe reflects E_fuzz(v) times weight times colour.
- Albedo scaling: everything under the fuzz (coat and base) is multiplied by 1 - weight * E_fuzz(v), with the albedo of a white fuzz (as MaterialX's layering does). A white fuzz over a white base reflects 1; a coloured fuzz absorbs the rest.
- Sampling: the fuzz is one more lobe (`opaqueLobeTypeFuzzReflection`), chosen with probability luminance(weight * colour) * E_fuzz(v), with the diffuse lobe's minimum-probability thresholds; the other lobes' probabilities get the factor above. It is sampled exactly (a cosine sample transformed by the matrix), so a sample's weight is weight * colour * E_fuzz(v).
- Signals: the fuzz goes to the diffuse signal, and the integrators treat its lobe as diffuse (`opaqueLobeTypeIsDiffuseReflection`: first-lobe classification, Russian roulette, ReSTIR GI, SHaRC, sky gather). The diffuse albedo guide of a fuzzy pixel is weight * colour * E_fuzz(v) + (1 - weight * E_fuzz(v)) * albedo, so demodulation does not divide the fuzz by a dark base albedo (a black velvet with a white fuzz would otherwise lose its sheen at the 0.01 clamp). The `layers` twin of demodulation computes it from the integration surface's material and writes it back to the albedo image, which composite and DLSS-RR read; pixels without a fuzz keep their albedo. The specular albedo guide gets the factor 1 - weight * E_fuzz(v) as well. Debug view 921, `DEBUG_VIEW_PRIMARY_DEMODULATION_ALBEDO`, shows the primary albedo as demodulation leaves it (view 23 shows the G-buffer albedo before that); the `layers` kernels draw it, so it is black until a material with BSDF layers exists.
- Light selection: the approximate weight of light selection includes the fuzz as a Lambertian lobe of its albedo. The RTXDI target function uses the base lobes and the coat only; final shading, NEE, ReSTIR GI and indirect rays use the fuzz.
- PSR: a fuzzy pixel never takes reflection PSR.

Data: the BSDF entry carries the fuzz (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_FUZZ`, B bit 1): words 6 and 7 are the weight and the colour R, G, B, and the top byte of word 5 (next to the coat darkening) is the roughness, unorm8 each (`documentation/SurfaceMaterialExtension.md`). Coat and fuzz share interaction flag bit 5 (`OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS`): with it set, a G-buffer read fetches the coat and fuzz words from the material, and each lobe is present when its weight is above 0. In flight the interaction holds the fuzz word (`fuzzData`); the roughness rides in the coat's second word (`coatData1`, top byte). The fuzz code is in the `layers` kernels only.

Limits:

- The fuzz uses the base's shading normal. Thin-opaque diffuse transmission is not attenuated by the fuzz (only its lobe probability is), as for the coat.

## Energy table

`shaders/rtx/utility/bsdf_energy_table.slangh` holds the split-sum pair `(A, B)` of the specular lobe over 32 x 32 entries of n.v and perceptual roughness, both from 0 to 1 including the ends. The lobe's directional albedo is `F0 * A + f90 * B`, and `E = A + B`. The shader interpolates bilinearly. Each entry packs A and B as float16 into one word of a `static const` array, so no pass needs a new binding.

`scripts/gen_bsdf_energy_table.py` generates the header by integrating the lobe with visible-normal sampling. Run it without arguments to check that the checked-in header is current. The interpolated table is within 1 percent of the integral, except below n.v 0.03 at perceptual roughness under 0.25 (up to 5 percent).

`tests/rtx/unit/test_bsdf_energy.cpp` mirrors the lookup and the furnace integral on the CPU.

## Furnace debug view

Debug view 917, `DEBUG_VIEW_BSDF_FURNACE`, measures the BSDF in the engine. Each pixel builds a test material and integrates it under a uniform white environment with the material functions the path tracer uses and the current options, 8 samples per pixel and frame. A kernel of its own writes it, `integrate_direct_furnace_rayquery` (`BSDF_FURNACE=1`), bound in place of the integrate direct kernel only while the view is selected, so no other kernel carries the furnace code. It needs the integrate direct pass in RayQuery mode (`rtx.renderPassIntegrateDirectRaytraceMode`, the default); in RayQueryRayGen mode the view shows nothing.

- R: throughput over lobe probability of `opaqueSurfaceMaterialInteractionCalcSample`, as indirect rays use it.
- G: `opaqueSurfaceMaterialInteractionCalcProjectedWeight` over `opaqueSurfaceMaterialInteractionCalcSolidAnglePdf` for the same directions, as light sampling and MIS use them.

The screen is a grid of 4 columns and 24 rows. The columns are n.v 1.0, 0.7, 0.4 and 0.2.

| Rows | Content |
|---|---|
| 0, 1 | Calibration: constants 0, 0.5, 1, 1.5 and 0.25, 0.75, 1.25, 2 in R and G |
| 2 to 7 | White metal (albedo 0, F0 1) at perceptual roughness 0.1, 0.3, 0.5, 0.7, 0.85, 1 |
| 8 to 23 | White non-metal (albedo 1) at F0 0.04, 0.2, 0.5, 0.86, each at perceptual roughness 0.2, 0.5, 0.8, 1 |

Debug view 918, `DEBUG_VIEW_BSDF_FURNACE_COAT`, puts a white coat (weight 1, IOR 1.6, darkening 1) over the same materials, with the coat's perceptual roughness 0.5, 0.25, 1 and 0 by row (row mod 4), so the dielectric rows pair a sharp coat with the roughest base and a rough coat with the sharpest one. With the energy-conserving BSDF on (mode 1 or 2) it is the OpenPBR coat and every cell should read 1; in Legacy it is dev's clear coat.

Debug view 919, `DEBUG_VIEW_BSDF_FURNACE_FUZZ`, puts a white fuzz (weight 1) over the same materials instead, with the fuzz roughness 0.5, 0.25, 1 and 0.1 by row (row mod 4). Debug view 920, `DEBUG_VIEW_BSDF_FURNACE_COAT_FUZZ`, puts both the coat of 918 and the fuzz of 919 over them. Every cell should read 1 with the mode at 1 or 2; Legacy has no fuzz.

To read it, set `rtx.debugView.minValue = 0` and `rtx.debugView.maxValue = 4`, turn on debug view accumulation (`rtx.debugView.accumulation.enable`, with `resetOnCameraTransformChange` off and a few thousand frames), wait until it converges, capture the screen and average each cell. Without accumulation, single pixels of the noisy estimates clip at the display maximum and the 8-bit rounding of noisy pixels biases the cell means. Restart the accumulation after changing an option. The calibration rows map pixel values back to furnace values.
