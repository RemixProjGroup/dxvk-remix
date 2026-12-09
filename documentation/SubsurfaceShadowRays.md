# Subsurface shadow rays that stop at the first hit

`rtx.shadowRays.firstHitSubsurface` (default off; dev menu: Shadow / Visibility Rays, "Subsurface Shadow Rays Stop at
First Hit"). The idea and the analysis come from vidrug's pull request "Subsurface shadow rays stop at the first opaque
hit" (Kim2091/dxvk-remix #5).

## What it changes

Diffusion-profile subsurface scattering traces three shadow rays per sample in `rtxcr_material.slangh`: the profile
sample (`evalSssDiffusionProfile`), the transmission boundary term and the single-scattering sample
(`evalSingleScatteringTransmission`). They are traced with `visibilityModeAccurateHitDistance`, so an occluded ray keeps
traversing after an opaque hit to look for a closer one, and evaluates the non-opaque candidates (cutouts, translucent
and subsurface surfaces) it meets on the way.

The callers read only `hasOpaqueHit`, `attenuation` and `rayDirection`, never `hitDistance`. With the option on, the
ray query uses `RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH` and ends at the first confirmed opaque hit:

- An opaque hit zeroes the attenuation in either mode, and the caller skips the sample.
- Without an opaque hit nothing is committed, so both modes visit the same candidates. Only the order of the
  attenuation multiplications can differ, so the result can differ by float rounding.
- `traceVisibilityRay` also passes the hit distance to the volumetric attenuation. That only differs for an occluded
  ray, whose attenuation is already zero.

The image should be the same, and only occluded subsurface shadow rays get cheaper. The gain depends on how many pixels
take the diffusion-profile path and how many of their shadow rays are blocked.

## How it is built

A runtime switch, as `rtx.shadowRays.firstHitPrimaryNee` is. The three calls use `SSS_SAMPLE_VISIBILITY_MODE`, which
adds `visibilityModeAccurateHitDistanceOptionalSubsurface`. `traceVisibilityRay` then reads
`cb.shadowRayFirstHitSubsurface` to choose the ray flags and whether a committed hit ends the loop.

- Kernels without the diffusion-profile path (the NoSss, Lean and LeanCore direct kernels, and every other pass) do not
  read the switch, so their code is unchanged. `shadowRayFirstHitSubsurface` is the last member of `RaytraceArgs`, so no
  other member moves. Checked on `integrate_direct.slang` with `INTEGRATE_DIRECT_SSS_PROFILE=0`: the SPIR-V differs only
  in the constant buffer's type, which gains the member.
- The kernels with the diffusion-profile path (the Full direct kernels) read the switch even with the option off: one
  constant read and a uniform branch per subsurface shadow ray, and no second copy of the traversal. Checked on the Full
  `integrate_direct.slang`: 111 more SPIR-V instructions (0.04 %), 12 more conditional branches and the same number of
  ray queries.
- A shader variant would have kept the Full kernels byte-identical, but would double every direct kernel with the
  diffusion-profile path for a switch that is meant to be decided by one A/B.

## A/B procedure

The question is whether the option saves GPU time and leaves the image alone. If it does, it becomes the only behaviour
and the switch goes; if it does not, it is deleted.

Scene: a static camera on characters or creatures with diffusion-profile subsurface materials covering a large part of
the screen, lit by lights that are partly blocked (shadows across skin, a light behind thin parts for transmission).
Check that the frame uses the diffusion-profile path: the SSS TLAS has instances (`sss=` in the `[TlasAB]` line of the
perf log), so the direct integration runs a kernel with the diffusion-profile path rather than a slim NoSss one. A
second view without subsurface materials is the control, where nothing may change.

Timing:
1. Use one run and toggle the option in the dev menu, so the scene, drivers and clocks stay the same.
2. Hold each state for the same time (for example 30 s), and switch at least three times (off, on, off, on, ...).
   GPU time drifts with temperature, so one switch is not enough.
3. Compare the `DirectIntegration` (RTXDI) or `DirectIntegrationLightBVH` stage of `[PerfGpu]` between the off and on
   windows. Only that stage can change. With `rtx.lightSampling.logDirectStats` on, each `[LightSamplingStats]` line
   names the state as `firstHitSubsurface=`.

Screenshots:
1. Same view, camera still, option off: capture the frame. Then option on: capture again. Repeat with
   `rtx.useDenoiserReferenceMode = True` after the accumulation has converged
   (`rtx.accumulation.numberOfFramesToAccumulate`), which removes the denoiser from the comparison.
2. Keep the captures lossless at native resolution (PNG from the HDR dump, no JPEG, no downscale), and compare 1:1 crops
   of the subsurface areas and their shadow edges, plus a difference image.
3. Expected: identical, or a PSNR that only float rounding explains. Any structure in the difference image (an edge, a
   shadow that moves, a brighter ear) means a caller reads more than the code above says, and is a bug.
