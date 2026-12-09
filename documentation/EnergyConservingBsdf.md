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

Unchanged: the opacity lobe, the thin-opaque transmission above the Lambert distance of 0.05 (at or below it the material gets thin-walled transmission, `documentation/FoliageSystem.md`, "Thin-walled transmission"), PSR (a mirror has a compensation factor of 1), the approximate weight used for light selection, thin-film Fresnel (it replaces the Fresnel term inside the compensated lobe), and translucent materials.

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
- **Light selection and PSR.** The approximate weight of light selection and the RTXDI target function include the coat. Reflection PSR merges a mirror coat with a mirror base into one dirac whose throughput is the sum of both lobes ("Coat and PSR" below). With `rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr`, a mirror coat over a rough or diffuse base and a rough coat over a base mirror split the mirror lobe off as a PSR ray ("Split coat PSR" below). The denoiser roughness guide blends from the base's roughness to the coat's by the coat's share of the specular energy. The specular albedo guide that demodulation divides by (and the composite multiplies back) is `base x (1 - w E_coat) x mix(1, coat colour, w) + w E_coat` for a pixel with the OpenPBR coat, so a mirror coat's reflection is not divided by the base's small specular albedo; it is computed in the `layers` twin of demodulation from the integration surface's material and the layer image's per-pixel weight. The legacy coat keeps dev's guide.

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

A per-pixel weight cannot be fetched again from the material where only the G-buffer is read (direct lighting, NEE, ReSTIR GI, RTXDI, PSR, demodulation). So the G-buffer keeps every layered pixel's coat weight, coat roughness and metalness (for the metal tint, "Metal tint (F82)") in two RGBA8 images, "primary layers" and "secondary layers" (the secondary surface's, for PSR; A is spare), and those reads take the weight and metalness from there for a material with these flags or a metal tint. The images exist from the first frame in which such a material is created, and are kept from then on; scenes without one allocate nothing. Only the `layers` kernels write or read them.


### Coat and PSR

Reflection PSR follows one mirror direction, so every lobe present must be a dirac along the shading normal. Under the energy-conserving BSDF a coated pixel takes reflection PSR when it has no diffuse lobe, no emission, and each present specular lobe (the base where its F0 reaches the threshold, the coat where its average reflectance `w * F_avg(ior)` does or it is a mirror) is a mirror. The attenuation is then `F_base * baseWeight + w * F_coat * ms_coat`, the sum of the two lobes' sampled throughputs for the mirror direction. F_base is the base's Schlick, F82-tint (a metal-tinted base, see "Metal tint (F82)") or thin-film Fresnel; a metal tint does not change the presence test, since F82 keeps F0 at normal incidence. The PSR prepare pass loads the coat words for flagged pixels, with the primary layer image's per-pixel weight where the material has coat weight sources; a flagged pixel whose layer words are all 0 takes no PSR (a metal tint alone keeps it). Under a coat, a thin film makes the base lobe present even where the base F0 is below the threshold, so a rough film blocks PSR and a mirror film keeps its colour in the attenuation. With the legacy BSDF a coated pixel takes no PSR, as on dev.

A pixel where only one of the two specular lobes is a mirror (a mirror coat over a rough or diffuse base, or a rough coat over a base mirror) takes no merged PSR: the rough lobe would have to be integrated at the mirror's surface, which PSR replaces. With `rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr` it can split the mirror lobe off instead ("Split coat PSR" below).

### Split coat PSR

`rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr` (default off; "OpenPBR Coat Split PSR" in the menu) gives reflection PSR to coated pixels where only one of the two specular lobes is a mirror. Off, these pixels take no PSR, as in "Coat and PSR".

The mirror lobe leaves as a reflection PSR ray, and its surface becomes the primary surface (the mirror image, with RTXDI and the dense passes). The first hit with its other lobes stays as the secondary surface (the kept surface), the way glass keeps its reflection beside its transmission. Each frame one of the two is integrated, the PSR surface with probability p and the kept surface with 1 - p, each weighted by 1 / its probability (`SharedIntegrationSurfacePdf`). p is the PSR throughput's luminance over the sum of it and the kept surface's reflectance, clamped to [0.25, 0.75] (`bsdf_split_psr.h`), so neither surface goes many frames unlit. The choice draws from its own blue-noise stream (offset `kSplitCoatPsrRngOffset`), since the prepare pass's default stream is the one Integrate Direct starts from, and sharing it would restrict Integrate Direct's first sample to one side of p. Glass's selection still shares that stream.

Two cases, both with the throughputs of "Coat and PSR" for the mirror direction mu = n.v:

- **Mirror coat over a rough or diffuse base.** The PSR ray carries the coat: w x F_coat(mu) x MS_coat(mu) x fuzz factor. The kept surface is the first hit without the coat lobe (`OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_COAT_LOBE_IN_PSR`, interaction flag bit 6, set on the interaction only and outside the G-buffer flag bits: the lobe's probability is 0 and both light evaluations leave it out), and its base lobes keep the coat's attenuation and tint. Its reflectance for p is luminance((1 - w E_coat) x mix(1, coat colour, w) x (E_spec + albedo (1 - E_spec))) x fuzz factor. A thin film or a metal tint on the base is kept.
- **Rough coat over a base mirror.** The PSR ray carries the base mirror: F_base(mu) x (1 - w E_coat(mu)) x mix(1, coat colour, w) x fuzz factor, with the metal-tinted Fresnel where the base has a metal tint. The kept surface is the first hit with a base F0 of 0, so only the coat lobe is left (the base has no diffuse lobe in this case). Its reflectance for p is w E_coat(mu) x fuzz factor. The coat must count in the merged test (a fainter coat leaves merged PSR on), and the base must have no thin film, since a film keeps the base lobe present at F0 0. At F0 0 the metal tint term is 0 as well, so the kept base reflects nothing.

The two parts sum to the whole BSDF along every direction, so the energy matches PSR off. As for merged PSR, glints of analytic lights on the mirror lobe come only from the PSR ray.

Minimum share: a pixel is split only where the PSR throughput carries at least a quarter of the two surfaces' reflectance (`BSDF_SPLIT_PSR_MIN_SHARE`, 0.25); below it the pixel takes no PSR, as with the option off. Splitting a faint mirror lobe would move the surface that carries most of the light into the secondary surface, which has no RTXDI or ReSTIR GI, is lit only on some frames, and has one combined denoiser and the mirror image's motion vectors outside DLSS-RR. A typical case is a thin water coat (F0 0.02) over a rough ground: seen from standing height it carries a few percent of the pixel and is not split, and toward grazing, where the coat's Fresnel rises, it is. The threshold is a seam that follows the Fresnel curve, so it sits at a view angle on a flat surface. Since the minimum equals the probability's lower bound, a split pixel's probability is never raised by that bound.

Not split: a fuzz, emission, opacity below 1, subsurface scattering, a height texture, a negative n.v or n.l, and pixels with transmission PSR. The split runs in the PSR prepare pass of the `layers` kernels. The G-buffer pass with inline PSR sampling (with NRC) does not split, and those pixels take no PSR.

How the passes see it:

- Flags: `GeometryFlags::splitPSR` (bit 10) and `splitPSRCoat` (bit 15, the coat case). The first hit of the `layers` kernels clears them and the prepare pass's layer path assigns them; the base kernels leave them undefined. So every reader also tests `cb.opaqueMaterialArgs.enableSplitCoatPsr`, which the runtime clears in the constants on frames without the `layers` kernels. `performPSTR` is set as well, without a transmission ray, so composite, the RR prepare pass and NRD treat the pixel as one with two surfaces, unchanged. The transmission PSR pass skips it (it is not in the compact transmission list either), and the reflection PSR pass writes the primary surface.
- The PSR prepare pass copies the first hit from the primary images to the secondary images before the PSR pass replaces them: attenuation, linear view Z, hit distance, normal, roughness, albedo, base reflectivity, the denoiser normal and roughness, motion and the layer texel. The ray and surface interaction are copied only on frames that integrate the kept surface, as for any secondary surface.
- The Shared images keep the PSR surface every frame, since the passes that shade the primary surface densely read them. The kept surface's material data 0 and surface index go to `SecondaryLayerSurface` (`R32G32_UINT`, 8 bytes per pixel, allocated on the first frame with the option on and the `layers` kernels bound), and Integrate Direct reads the kept surface from it (`polymorphicSurfaceMaterialInteractionReadSplitFromGBuffer`), with its layer words loaded from its own material. The shadow terminator offset is the first hit's on frames that integrate the kept surface: the reflection PSR pass of the `layers` kernels reads it before the resolve and writes it back after.
- Denoiser guides stay the same every frame, since composite remodulates every frame. The PSR surface takes the layered guides whichever surface is integrated. The kept surface's specular guide is the base's Schlick guide below a mirror coat (without the metal tint), and w E_coat(mu) x fuzz factor above a base mirror, stored by the prepare pass in `SecondaryAlbedo.w`. Its denoiser roughness is the base's below a mirror coat, and the coat's above a base mirror.

Cost: one 8-byte-per-pixel image while the option is on, and the split code in the `layers` kernels only.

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

- The fuzz uses the base's shading normal. Thin-walled transmission passes the fuzz and the coat on both faces (`documentation/FoliageSystem.md`, "Thin-walled transmission"). The Hanrahan model above the Lambert distance is not attenuated by them (only its lobe probability is).
## Thin film

Where the energy-conserving BSDF shades a material with a thin film (`thin_film_thickness_constant`, the albedo alpha with `thin_film_thickness_from_albedo_alpha`, or `rtx.opaqueMaterial.enableThinFilmOverride`), the film is OpenPBR's instead of the legacy one. Elsewhere (Legacy mode, or Opt-in on a material without OpenPBR inputs) the legacy film is unchanged, including its two suspect lines (PLAN W9).

- Reflectance: the Airy sum of a non-absorbing film of IOR 1.5 (`BSDF_THIN_FILM_DEFAULT_IOR`, the legacy film's; OpenPBR's default is 1.4) between the outside medium and the base, both with real IORs, s and p polarisation averaged, integrated over the spectrum as Belcour and Barla 2017 (MaterialX's `mx_fresnel_airy`): the reflectance is a Fourier series in the phase, C0 + sum 2 Cm cos(m phase), and each cos(m k opd) becomes the response of the CIE 1931 matching functions (their Gaussian fits) at m x opd, converted to linear sRGB and normalised per channel so that opd 0 is white. Orders 1 to 3 are evaluated, and higher ones take the third order's response, so thickness 0 sums the whole series. Each colour channel keeps its own base IOR from that channel's F0, so a metal keeps its colour at thickness 0, where the result is the base's exact Fresnel reflectance (not Schlick). Thick films fade to the incoherent sum (no colour above about 2000 nm). The unit test checks the result against a direct spectral integral (Airy per nm from 380 to 780 nm against the CIE functions) within 0.02 per channel. `shaders/rtx/utility/bsdf_thin_film.h`, shared with `tests/rtx/unit/test_bsdf_thin_film.cpp`.
  - Before 2026-12-08 each channel took one wavelength (630, 532, 465 nm) with a 40 nm Gaussian damping. Without the matching functions' overlap and the matrix to sRGB, that lost most of the colour of the stronger films: 500 nm of IOR 2 on iron at 40 degrees gave (0.22, 0.13, 0.17) against the reference's magenta (0.26, 0.08, 0.19).
  - A film that matches the base's IOR is invisible, as in nature: the default film IOR 1.5 on a dielectric of F0 0.04 (IOR 1.5) shows no colour at any thickness. Author `thin_film_ior` (OpenPBR's 1.4 gives a faint film, 2.0 a strong one) for colour on a dielectric.
- Under a coat the medium above the film has the IOR mix(1, coat IOR, coat weight) (OpenPBR). The light reaches the film refracted by the coat (`bsdfThinFilmCosineBelow`), and the base IOR is the coat's IOR times the IOR of the base's F0, which is already relative to the coat there (`opaqueCoatCalcDielectricScale`). So a film and base that match the coat reflect nothing, and a base less dense than the coat is taken as the same ratio above it (the F0 does not tell the two apart). Before 2026-12-08 the film took the air angle in the coat's medium and the coat-relative F0 as an IOR over air: a base matched to a coat of IOR 1.5 became IOR 1 under it, with total internal reflection beyond 42 degrees, so a filmed coated sphere showed a mirror shell around a smaller red ball.
- Energy: the lobe uses the film's reflectance at v.h; the energy terms (multiple-scattering factor, the directional albedo the diffuse gets the rest of, lobe choice) use the film's reflectance at n.v as a constant Fresnel: albedo = R(n.v) x E x (1 + R(n.v) (1 - E) / E). Before, the energy terms used the Schlick F0 while the lobe used the film, so a white dielectric with a film reflected more than 1 (Stages 1 to 4, all modes but Legacy).
- The film is in the `layers` kernels only (integrate direct and the G-buffer, where the legacy film is too; indirect bounces have no film, as before). A thin-film material selects them outside Legacy (sticky, as its scene bit), so its look never depends on an unrelated coated material.
- The film IOR is OpenPBR's `thin_film_ior` where authored (USD `thin_film_ior`), else 1.5. It is stored as (ior - 1) / 2 in the high byte of entry B word 11 (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_THIN_FILM_IOR`), with byte 0 meaning the default (`bsdfThinFilmIorFromByte`), so its range is [1 + 2/255, 3] at 8-bit precision. An authored IOR makes the material count as OpenPBR in the mode "All opaque materials", so like any OpenPBR input it also switches the diffuse to the material's own `base_diffuse_roughness` (default 0, Lambert) instead of the roughness derived with `diffuseRoughnessScale`.

## Metal tint (F82)

OpenPBR's `specular_color` tints the Fresnel of the metal part of a material, as OpenPBR specifies: Hoffman's F82-tint model, `F(mu) = Schlick(mu) - b mu (1 - mu)^6` with `b = Schlick(1/7) (1 - tint) / (1/7 (6/7)^6)` per channel (`shaders/rtx/utility/bsdf_f82.h`, shared with `tests/rtx/unit/test_bsdf_f82.cpp`). The reflectance at about 82 degrees becomes the tint times Schlick's, so gold and copper redden toward grazing. A white tint gives b = 0, Schlick's Fresnel exactly. `specular_color` keeps scaling the dielectric F0 as before.

There is no global option: like the coat and the fuzz, the tint is opted in per material, by a non-white `specular_color` on a material the energy-conserving BSDF shades that can have a metal texel (a metallic constant above 0, a metallic texture, spec/gloss metalness, or a masked layer with a metallic value above 0). `rtx.opaqueMaterial.metallicBias`, a debugging option, is not taken into account.

- Partly metal texels: OpenPBR tints only the metal lobe, so b is metalness x b(metal F0). The texel's F0 is already mix(dielectric F0, base colour, metalness), and Schlick at 1/7 is linear in F0, so the metal's share is recovered as Schlick(F0, 1/7) - (1 - metalness) Schlick(0.04, 1/7), kept between metalness x Schlick(F0, 1/7) and metalness x f90 (`bsdfF82TexelCoefficient`). It is exact for full metals and where the dielectric F0 is 0.04; another dielectric F0 (a specular level, specular occlusion, a coat) shifts the recovered share within those bounds.
- Low F0 with a dark tint: the model's Fresnel would dip below 0 near 1/7 (below F0 0.3 at tint 0, for example). b is capped at the largest value that keeps it at or above 0 for every angle (`bsdfF82MaxCoefficient`, a fit that stays at most 7 percent below the exact bound), so the lobe and the energy table see the same Fresnel. Such a tint reflects a little more toward grazing than authored. The cap is inactive for F0 of 0.5 or more with any tint above 0.04, and for F0 0.04 from tint 0.34.
- Metals only: OpenPBR also scales the metal Fresnel by `specular_weight`; here metals ignore it, as before.
- Energy: the lobe's directional albedo is `F0 A + f90 B - b C` (the energy table's third channel, see "Energy table"), and the multiple-scattering factor uses the average Fresnel `F0 + (f90 - F0) / 21 - b / 126`. The lobe probabilities, sampling, light weights (including the RTXDI target, where the primary surface is integrated) and the reflection PSR attenuation all use the tinted Fresnel, so a tinted mirror reflects the same with PSR on or off. The demodulation guide's base part uses the tinted energy too (the `layers` twin of demodulation), so the denoisers see the tinted reflectance. The legacy thin-opaque transmission keeps Schlick's; thin-walled transmission uses the tinted energy.
- Data: the tint is in entry B word 10 and the low byte of word 11 (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_METAL_TINT`, unorm8 R, G, B). A tint that quantises to white is not stored, so those materials keep their entry and hash. The per-pixel metalness is not in the G-buffer: it comes from material creation (8 bits, in flight in the interaction) and reaches the G-buffer passes through the layer images' third channel (see "Coat weight sources"), which a metal-tinted material allocates as a per-pixel coat weight does. Passes without the layer images use no tint. Recovering the metalness from the G-buffer's albedo and F0 was rejected: specular occlusion, the dielectric specular level and the coat's IOR scale all change F0 after the mix, so the solve fails on exactly those materials (see "Energy table").
- With a thin film the film wins where the film is evaluated (integrate direct and the G-buffer, see "Thin film"). Where it is not (NEE, ReSTIR GI final shading, the RTXDI target, indirect bounces) a filmed, tinted metal uses F82.
- The code is in the `layers` kernels only. A metal-tinted material selects them, as a coated one does.


## Energy table

`shaders/rtx/utility/bsdf_energy_table.slangh` holds the split-sum pair `(A, B)` of the specular lobe over 32 x 32 entries of n.v and perceptual roughness, both from 0 to 1 including the ends. The lobe's directional albedo is `F0 * A + f90 * B`, and `E = A + B`. The shader interpolates bilinearly. Each entry packs A and B as float16 into one word of a `static const` array, so no pass needs a new binding.

`scripts/gen_bsdf_energy_table.py` generates the header by integrating the lobe with visible-normal sampling. Run it without arguments to check that the checked-in header is current. The interpolated table is within 1 percent of the integral, except below n.v 0.03 at perceptual roughness under 0.25 (up to 5 percent).

A second array, `bsdfGgxF82TintTable`, holds the lobe's integral `C` of the F82-tint term `v.h (1 - v.h)^6` (two float16 entries per word), for OpenPBR's metal `specular_color`: `F82(mu) = Schlick(mu) - b mu (1 - mu)^6` with `b = Schlick(1/7) (1 - tint) / (1/7 (6/7)^6)`, so the tinted lobe's albedo is `F0 * A + f90 * B - b * C` and its hemispherical average Fresnel `F0 + (f90 - F0) / 21 - b / 126`. `--verify-f82 <json>` checks both against a brute-force integral of the tinted lobe (F0 0.5 to 0.95, tint 0 to 1, perceptual roughness 0.05 to 1, n.v 0.05 to 1): with `C` the table is within 4.2 percent (1.1 percent for tint 0.5 or more; plain Schlick, tint 1, is at 0.7 percent from the interpolation alone), without it up to 780 percent at tint 0 and 100 percent at tint 0.5 near grazing. The average-Fresnel closed form matches to 1e-12. It also checks the metalness solve `d x^2 - (f + a) x + a = 0`, `x = 1 - m` (albedo `a`, F0 `f`, dielectric F0 `d`): exact to 1e-14 where the base colour is brighter than the dielectric F0, wrong where F0 was scaled after the mix (specular occlusion 0.8: up to 0.95, mean 0.06).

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

Debug view 922, `DEBUG_VIEW_BSDF_FURNACE_THIN_FILM`, puts the OpenPBR thin film on every material (the OpenPBR flag set, so Opt-in shades them too), with the thickness by row: 150, 375, 600 and 1200 nm for row % 4 = 0, 1, 2, 3. The white non-metals should read 1 (at most 1.02, the gate), the metals at most 1. In Legacy the materials keep the legacy film, which this view does not check.

Debug view 923, `DEBUG_VIEW_BSDF_FURNACE_METAL_TINT`, checks the metal tint. Rows 2 to 4 are full metals of F0 0.04, 0.1 and 0.2 with a tint of 0 at perceptual roughness 0.25, where b is capped. Rows 5 to 7 are partly metal texels of metalness 0.25, 0.5 and 0.75 (base colour 0.9 over a dielectric F0 of 0.04, tint 0.5, perceptual roughness 0.5, no diffuse). Rows 8 to 23 are metals of F0 0.8 with grey tints 0, 0.5, 0.8 and 1 by row group ((row - 8) / 4), at perceptual roughness 0.2, 0.5, 0.8 and 1 (row % 4). A tinted metal reflects less than 1, so B holds the reflectance the energy table predicts (the compensated lobe's directional albedo): R and G should match B in every cell, and tint 1 is plain Schlick. The view sets the tint on its materials directly, so it needs no tinted material in the scene.

Debug view 924, `DEBUG_VIEW_BSDF_FURNACE_THIN_WALLED`, checks thin-walled transmission (`documentation/FoliageSystem.md`, "Thin-walled transmission"). Every material is thin opaque (distance 0.01) with the OpenPBR flag, at perceptual roughness 0.5, and R and G count the light it transmits as well as the light it reflects (the environment is white on both sides). Rows 2 to 5 are white bases (albedo 1, F0 0.04) with t = 0.25, 0.5, 0.75 and 1, so the share is the same. Rows 6 to 9 add a white coat (perceptual roughness 0.25), rows 10 to 13 a white fuzz (roughness 0.5), rows 14 to 17 both, with the shares of rows 2 to 5 (row % 4). Rows 18 to 21 are white bases with t = 0.5 at F0 0.04, 0.2, 0.5 and 0.86. Rows 22 and 23 have albedo 0.25 with t = 0.5 and 1, where the share clamps to 1. B holds the closed form E_spec + (1 - E_spec) ((1 - s) albedo + t) for the rows without layers and 0 for the layered rows. Gates: the white rows without layers read 1 (0.98 to 1.02), R and G match B, and the layered rows read at most 1.02 (they read less than 1, because the coat and fuzz on the far face reflect part of the transmitted light back, which the model does not follow). In Legacy the materials keep the legacy thin-opaque models, where R and G disagree.
