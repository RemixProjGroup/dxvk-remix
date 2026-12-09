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

The clear coat (`documentation/ClearCoatMaterial.md`) is layered over either BSDF unchanged: its lobe and its attenuation of the base are the same in both modes.

## Per-material opt-in and OpenPBR inputs

A material opts in with the USD input `inputs:bsdf_model = 1` on `AperturePBR_Opacity`. With Opt-in materials only, those materials use the energy-conserving BSDF and all others stay legacy.

Its OpenPBR inputs apply only where the energy-conserving BSDF shades it (opted in under mode 1, or any material under mode 2); the legacy BSDF never sees them:

- `specular_weight`, `specular_color`, `specular_ior`: the dielectric F0 becomes `weight * color * ((ior - 1) / (ior + 1))^2`, folded in when the material is built, as dielectric specular is. The defaults (1, white, 1.5) give 0.04. A material that also has a dielectric F0 of its own (`remixapi_MaterialInfoDielectricSpecularEXT`) keeps that F0 in place of the IOR's, and weight and colour scale it.
- `base_diffuse_roughness`: the EON diffuse roughness (0 = Lambert), 8 bits, instead of `diffuseRoughnessScale` times the specular roughness.

The MDL `AperturePBR_Opacity` declares the inputs (`anno::unused`), so other runtimes ignore them. Materials without them keep their material keys: the inputs enter a material's hash only with a non-default value.

The BSDF entry carries the opt-in (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR`) and the diffuse roughness (B word 31, low byte; `documentation/SurfaceMaterialExtension.md`); the interaction flag bit 4 (`OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_OPEN_PBR`) carries the opt-in through the G-buffer. The G-buffer has no room for the diffuse roughness, so passes that read a primary surface from it fetch it from the material's BSDF entry for flagged pixels only.

The opt-in code is in the `layers` kernels only (`docs/ShaderVariants.md`): the first material with OpenPBR inputs that the mode lets the new BSDF shade selects them, as a clear coat does, so scenes without such materials run the same kernels as before.

Limits: in mode 1 the denoiser's specular albedo guide stays the legacy fit for opted-in pixels (demodulation has no per-pixel flag; the image's energy is unaffected), and the RTXDI target function uses Lambert for them.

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

To read it, set `rtx.debugView.minValue = 0` and `rtx.debugView.maxValue = 4`, turn on debug view accumulation (`rtx.debugView.accumulation.enable`, with `resetOnCameraTransformChange` off and a few thousand frames), wait until it converges, capture the screen and average each cell. Without accumulation, single pixels of the noisy estimates clip at the display maximum and the 8-bit rounding of noisy pixels biases the cell means. Restart the accumulation after changing an option. The calibration rows map pixel values back to furnace values.
