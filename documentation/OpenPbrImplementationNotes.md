# OpenPBR in Remix Plus: what is implemented and where it differs

This page is for renderer developers who want to implement OpenPBR Surface in their own path tracer, or port the
Remix Plus version. It lists which parts of OpenPBR 1.1 the energy-conserving opaque BSDF implements, how each part
is built, and every place where it differs from the specification, with the reason.

How the BSDF works in full is in [EnergyConservingBsdf.md](EnergyConservingBsdf.md). How to use it as a mod or plugin
author is in [EnergyConservingBsdfGuide.md](EnergyConservingBsdfGuide.md). This page does not repeat those; it points
into them.

## Scope

Remix Plus does not implement OpenPBR as a whole material model. It builds OpenPBR's opaque layer stack on top of the
existing Remix opaque material (`AperturePBR_Opacity`), so that existing content keeps working and gains energy
conservation without being re-authored:

```
fuzz            (OpenPBR fuzz, LTC sheen)
coat            (OpenPBR coat, dielectric GGX)
thin film       (OpenPBR thin film, Airy, on the base specular)
base specular   (GGX + multiple scattering, dielectric or F82-tinted metal)
base diffuse    (EON diffuse, energy-coupled to the specular)
```

Layers are combined by albedo scaling, as in OpenPBR and MaterialX: each layer passes on `1 - (its directional
albedo for the view)` to everything below it.

Not part of this BSDF: translucent materials (glass and water keep the Remix translucent model), Remix's subsurface
scattering, and the portal and ray portal materials. See "Not implemented" below.

## Parameter map

Every OpenPBR input, what Remix Plus does with it, and the USD input or Remix API field that carries it.
"Remix" means a parameter that already existed in `AperturePBR_Opacity` and keeps its Remix definition.

| OpenPBR | Status | Remix Plus input | Notes |
| :-- | :-- | :-- | :-- |
| `base_weight` | Remix | (folded into `diffuse_color`) | No separate input. |
| `base_color` | Remix | `diffuse_color_constant` / texture | |
| `base_metalness` | Remix | `metallic_constant` / texture | |
| `base_diffuse_roughness` | Implemented | `base_diffuse_roughness` | EON. Default 0 (Lambert), as OpenPBR. |
| `specular_weight` | Partly | `specular_weight` | Range [0, 1], multiplies F0. Ignored on metals. See "Specular". |
| `specular_color` | Implemented | `specular_color` | Dielectric F0 tint, and the F82 tint on metals. |
| `specular_roughness` | Remix | `reflection_roughness_constant` / texture | Perceptual roughness, alpha = r^2. |
| `specular_roughness_anisotropy` | Remix | `anisotropy` (Remix) | Remix's own anisotropy mapping, not OpenPBR's. |
| `specular_ior` | Implemented | `specular_ior` | Converted to F0 when the material is built. |
| `coat_weight` | Implemented | `clear_coat_weight` | Also a per-pixel weight texture and a roughness ramp (extensions). |
| `coat_color` | Implemented | `clear_coat_color` | |
| `coat_roughness` | Implemented | `clear_coat_roughness` | Default 0.05, OpenPBR's is 0. |
| `coat_roughness_anisotropy` | Not implemented | | The coat is isotropic. |
| `coat_ior` | Implemented | `clear_coat_ior` | Default 1.5, OpenPBR's is 1.6. |
| `coat_darkening` | Implemented | `clear_coat_darkening` | Default 0, OpenPBR's is 1. |
| `fuzz_weight`, `fuzz_color`, `fuzz_roughness` | Implemented | `fuzz_*` | Defaults as OpenPBR (0, white, 0.5). |
| `thin_film_weight` | Not implemented | | A film is on or off (thickness above 0). |
| `thin_film_thickness` | Remix | `thin_film_thickness_constant` (nm) | Remix's existing film input. |
| `thin_film_ior` | Implemented | `thin_film_ior` | Default 1.5, OpenPBR's is 1.4. |
| `emission_luminance`, `emission_color` | Remix | `emissive_intensity`, `emissive_color_*` | Remix units. Attenuated by the coat as OpenPBR specifies. |
| `transmission_*` | Not implemented | | Translucent materials stay on the Remix translucent model. |
| `subsurface_*` | Not implemented | | Remix's own subsurface scattering is kept. |
| `geometry_opacity` | Remix | opacity | |
| `geometry_thin_walled` | Partly | thin-opaque materials | Thin-walled transmission for foliage ([FoliageSystem.md](FoliageSystem.md#thin-walled-transmission)), not OpenPBR's thin-walled mode. |
| `geometry_normal` | Remix | normal map | |
| `geometry_coat_normal`, `geometry_coat_tangent` | Not implemented | | The coat and the fuzz use the base's shading normal. |
| `geometry_tangent` | Remix | | |

The same inputs are on the Remix API as `remixapi_MaterialInfoOpenPbrEXT` (API 1.12, `public/include/remix/remix_c.h`).

## The base

### Diffuse

The diffuse lobe is EON, the energy-preserving Oren-Nayar model (Portsmouth and others 2025), as in OpenPBR 1.1. It is
multiplied by `1 - E_spec(v)`, the directional albedo of the compensated specular lobe for the view direction, so the
diffuse gets exactly the light the specular does not reflect. A white non-metal under a white furnace returns 1.

Same as OpenPBR: the coupling uses the view direction only, so the diffuse lobe is not reciprocal. OpenPBR accepts
this. It matters for bidirectional methods; Remix Plus only traces from the camera.

Difference: a material without `base_diffuse_roughness` takes its diffuse roughness from a global option,
`rtx.opaqueMaterial.energyConservingBsdf.diffuseRoughnessScale` times the specular roughness (default 0, Lambert). This
is a convenience for legacy content that has no diffuse roughness. OpenPBR has no such coupling.

### Specular lobe

GGX with height-correlated Smith masking, sampled with visible normals (bounded VNDF for the coat). The multiple
scattering a single-scattering GGX loses is added back by Turquin's factor `1 + F_avg (1 - E) / E` (Turquin 2019),
with `E` read from a precomputed table (see "Energy table"). OpenPBR asks for an energy-conserving specular but does not
fix the method; Turquin's factor is the common choice.

**Difference: Schlick's Fresnel instead of the exact dielectric Fresnel.** OpenPBR defines the dielectric specular
with the exact unpolarised Fresnel of `specular_ior`. Remix Plus converts the IOR to F0 when the material is built and
then uses Schlick's Fresnel with that F0 and an f90. Reason: the whole lobe then has the split-sum form
`F0 * A + f90 * B`, so one 2D table gives the directional albedo of any F0 and f90, and the material only stores F0.
The exact Fresnel of IOR 1.5 and Schlick's with F0 0.04 differ by a few percent near grazing angles. The thin film is
the exception: it evaluates the exact Fresnel of the base (see "Thin film").

**Difference: f90.** The f90 of a non-metal is 1, as Schlick's model has it, whatever its F0. With
`rtx.opaqueMaterial.grazingFollowsBaseReflectivity` (default off) f90 follows F0 below the standard F0 of 0.04 and
reaches 0 at F0 0. This matters for `specular_weight` (next).

**Difference: `specular_weight`.** OpenPBR allows weights above 1 and defines the weight through a modified IOR. Remix
Plus clamps the weight to [0, 1] and folds it into F0 when the material is built:
`F0 = specular_weight * specular_color * ((ior - 1) / (ior + 1))^2`. With f90 at 1 (the default), a weight of 0
removes the specular at normal incidence but not at grazing angles. Metals ignore `specular_weight`; OpenPBR scales the
metal Fresnel by it. Reason: content made for the legacy BSDF has no specular weight, and metals keep their look.

A material that already carries its own dielectric F0 (`remixapi_MaterialInfoDielectricSpecularEXT`) keeps that F0 in
place of the IOR's; the weight and colour scale it.

### Metal

Metal texels use Hoffman's F82-tint model, as OpenPBR does: `F(mu) = Schlick(mu) - b mu (1 - mu)^6`, with `b` chosen so
the reflectance near 82 degrees is `specular_color` times Schlick's. `specular_color` white gives plain Schlick. Details:
[EnergyConservingBsdf.md, "Metal tint (F82)"](EnergyConservingBsdf.md#metal-tint-f82).

Differences:

- `b` is capped so the Fresnel never goes below 0 (it would for a low F0 with a dark tint), so such a tint reflects
  slightly more toward grazing than authored.
- Partly metal texels: Remix stores a texel's F0 already mixed (`mix(dielectric F0, base colour, metalness)`), not the
  two lobes apart. The metal's share is recovered from that mix to tint only the metal part. This is exact for full
  metals and for a dielectric F0 of 0.04, and approximate when something else changed the dielectric F0 (a specular
  level, a coat, specular occlusion). OpenPBR evaluates the dielectric and metal lobes separately and mixes them.
- As above, metals ignore `specular_weight`.

## Coat

OpenPBR's coat: a dielectric GGX lobe with its own roughness, IOR and weight, layered over the base by albedo scaling.
Details: [EnergyConservingBsdf.md, "Coat"](EnergyConservingBsdf.md#coat).

Same as OpenPBR:

- Everything under the coat, emission included, is multiplied by `(1 - w E_coat(v)) * mix(1, coat_color, w)`.
- The base's dielectric reflection uses the blended IOR ratio `mix(n_b, max(n_b / n_c, n_c / n_b), w)`, so a coat with
  the base's IOR removes the base's dielectric reflection.
- The base is roughened to `mix(r, min(1, (r^4 + 2 r_c^4)^(1/4)), w)`.
- Coat darkening multiplies the base albedo by `mix(1, (1 - K) / (1 - a K), w * darkening)`, with `K` the coat's
  internal reflectance, `K = 1 - (1 - F_avg(n_c)) / n_c^2` (`F_avg` from the fit of Kulla and Conty 2017).

Differences:

- **Defaults:** `coat_ior` 1.5 (OpenPBR 1.6), `coat_darkening` 0 (OpenPBR 1), `coat_roughness` 0.05 (OpenPBR 0).
  Reason: Remix already had a clear coat with these values, and a coat authored before OpenPBR must look the same.
  Content written for OpenPBR should set the IOR and darkening explicitly.
- **Schlick's Fresnel** for the coat, with the F0 of its IOR and f90 1, for the same table reason as the base.
- **Baked at material creation:** the roughening, the base F0 scale and the darkening are applied once when the
  material is built, per texel, not per shading point. The G-buffer then holds the coated base.
- **Darkening on the diffuse only:** the darkening multiplies the diffuse albedo, with that albedo as `a`. The base
  specular (and so a metal base) is not darkened. OpenPBR darkens the whole base, using an estimate of the base's albedo.
- **No coat normal and no coat anisotropy.** The coat uses the base's shading normal and is isotropic.
- **Extensions (not in OpenPBR):** a coat-weight texture channel and a ramp that removes the coat on rough texels
  (`clear_coat_roughness_ramp_min`, `_max`), for worn or partly coated surfaces. Both only multiply `coat_weight`.

## Fuzz

OpenPBR 1.1's fuzz: the LTC sheen of Zeltner, Burley and Chiang 2022, with the rational fits of MaterialX's
`mx_microfacet_sheen.glsl` (Apache License 2.0) for the albedo and the LTC matrix, so no table is needed. Everything
under the fuzz is multiplied by `1 - fuzz_weight * E_fuzz(v)`, with the albedo of a white fuzz, as MaterialX layers it.
Sampling is exact (a transformed cosine sample). Details:
[EnergyConservingBsdf.md, "Fuzz"](EnergyConservingBsdf.md#fuzz).

Differences:

- `fuzz_roughness` is clamped to [0.01, 1], the range of the fit.
- The fuzz uses the base's shading normal.
- Not in the specification, but worth knowing for a real-time renderer: the fuzz goes to the diffuse denoiser signal,
  and the diffuse albedo guide of a fuzzy pixel includes the fuzz, so demodulation does not divide a white sheen by a
  dark base colour.

## Thin film

OpenPBR's thin film: the Airy reflectance of a non-absorbing film between the outside medium and the base, s and p
polarisations averaged, integrated over the spectrum as Belcour and Barla 2017 (MaterialX's `mx_fresnel_airy`). Each
colour channel keeps its own base IOR, derived from that channel's F0, so a metal keeps its colour at thickness 0.
Under a coat the medium above the film has the IOR `mix(1, coat IOR, coat weight)`, as OpenPBR specifies. Details:
[EnergyConservingBsdf.md, "Thin film"](EnergyConservingBsdf.md#thin-film).

Differences:

- **Default `thin_film_ior` 1.5** (OpenPBR 1.4), to match the Remix film that existed before. A film whose IOR equals
  the base's is invisible, so on a dielectric of IOR 1.5 the default film shows no colour. Set the IOR explicitly.
- **No `thin_film_weight`.** A film is present where its thickness is above 0.
- **Metals and complex IOR:** the base IOR is real, derived from F0. OpenPBR's metal is the F82-tint model, which has no
  IOR, so any implementation has to choose one. Here the film replaces the F82 tint in the passes that evaluate the
  film, and the F82 tint applies in the others.
- **Energy:** the lobe uses the film's reflectance at `v.h`, but the energy terms (multiple scattering, the light left
  for the diffuse, lobe choice) use its reflectance at `n.v` as a constant Fresnel. Exact would need a table per
  thickness.
- **Where it is evaluated:** direct light and primary reflections. Indirect bounces see the base without the film.

## Not implemented

- Transmission (`transmission_*`) and OpenPBR's dielectric interior. Translucent materials keep the Remix translucent
  model.
- OpenPBR subsurface (`subsurface_*`). Remix's own subsurface scattering is kept and works with the new BSDF.
- `geometry_thin_walled` as OpenPBR defines it. Thin-opaque materials with a small subsurface distance get Remix Plus's
  thin-walled transmission for foliage instead.
- `coat_roughness_anisotropy`, `geometry_coat_normal`, `geometry_coat_tangent`, `thin_film_weight`.
- `specular_weight` above 1.

## Additions that are not OpenPBR

These are Remix Plus features that sit next to the OpenPBR BSDF. They are not needed for an OpenPBR implementation.

- **Specular occlusion** (`rtx.specularOcclusion.enable`, default off): reduces F0 for normal-map relief the path tracer
  cannot see. The lost specular energy goes to the diffuse only as far as `E_spec` drops.
- **Split coat PSR** (`rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr`, default off): a renderer-specific
  way to give a mirror coat over a rough base a sharp reflection with primary surface replacement.
- **Per-material opt-in and modes** (`rtx.opaqueMaterial.energyConservingBsdf.mode`): Legacy, opt-in only, and all
  opaque materials (the default).

## Energy table and validation

One table covers every lobe: `bsdf_energy_table.slangh`, 32 x 32 entries over `n.v` and perceptual roughness, holding the
split-sum pair `(A, B)` (directional albedo `F0 A + f90 B`, `E = A + B`) and a third term `C` for the F82 tint (albedo
`F0 A + f90 B - b C`). It is generated by `scripts/gen_bsdf_energy_table.py`, which also checks the checked-in header
and verifies the F82 term against a brute-force integral. The same table serves the base, the coat and the thin film's
energy terms. Details: [EnergyConservingBsdf.md, "Energy table"](EnergyConservingBsdf.md#energy-table).

Validation, which a port can reuse:

- **Furnace debug views** 917 to 924 integrate test materials under a uniform white environment with the path tracer's
  own sampling and evaluation code. A white material, with any combination of coat and fuzz, must read 1. See
  [EnergyConservingBsdf.md, "Furnace debug view"](EnergyConservingBsdf.md#furnace-debug-view).
- **Unit tests** in `tests/rtx/unit/`: `test_bsdf_energy`, `test_bsdf_coat`, `test_bsdf_fuzz`, `test_bsdf_f82`,
  `test_bsdf_thin_film` (against a direct spectral integral, within 0.02 per channel), `test_bsdf_material_params`.

## Where the code is

| Part | Files (under `src/dxvk/shaders/rtx/`) |
| :-- | :-- |
| Lobes, layering, sampling | `concept/surface_material/opaque_surface_material_interaction.slangh` |
| Energy lookups, Turquin factor | `utility/bsdf_energy.slangh`, `utility/bsdf_energy_table.slangh` |
| F82 tint | `utility/bsdf_f82.h` |
| Fuzz | `utility/bsdf_fuzz.slangh` |
| Thin film | `utility/bsdf_thin_film.h` |
| Coat weight ramp | `utility/bsdf_coat_ramp.h` |
| Specular occlusion | `algorithm/specular_occlusion.slangh` |
| Material inputs to F0 | `src/dxvk/rtx_render/rtx_scene_manager.cpp` (OpenPBR specular inputs) |

The `.h` files compile as both C++ and Slang, and the unit tests include them directly.

Third-party sources: the fuzz fits come from MaterialX (Apache License 2.0); a port must keep its notice. EON, Turquin's
factor, the F82-tint model and the Airy thin film are implemented from their papers.
