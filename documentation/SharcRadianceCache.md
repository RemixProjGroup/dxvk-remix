# SHARC Radiance Cache

SHARC (Spatially Hashed Radiance Cache) is a world-space cache of irradiance that lets indirect
paths terminate early. It is the fourth value of `rtx.integrateIndirectMode` (`3`), alongside
Importance Sampled, ReSTIR GI and the Neural Radiance Cache, and it uses the shader headers from
[NVIDIA-RTX/SHARC](https://github.com/NVIDIA-RTX/SHARC) 1.8.3, used unmodified from the
`submodules/sharc` git submodule (run `git submodule update --init submodules/sharc` on an existing
clone).

## How it works

Each frame runs three passes, all driven from `DxvkPathtracerIntegrateIndirect::dispatchSharc`.

**Update.** A sparse pass traces one extra path per NxN tile of the render target
(`rtx.sharc.updateTileSize`, 5 by default, so roughly 4% of pixels). It runs the ordinary indirect
integrator compiled as a SHARC update variant. At every eligible opaque vertex it inserts a cell
into the hash grid, keyed on position, distance level, normal octant and ray portal space. Lighting
gathered along the path is recorded per vertex and propagated back through the chain in reverse at
path end, so each cell is written once per path rather than once per contribution.
Under sparse rendering the source pixel is always one that was shaded this frame. The other pixels hold
an older frame's finished light, scaled by the sampling rate, which would feed itself through the cells.

Two behaviours extend the SDK integration guide:

- The camera-visible primary vertex is deposited as well (`rtx.sharc.updatePrimaryVertex`), valued
  as its diffuse part only: the direct pass RTXDI diffuse lighting plus the sampled continuation
  when the first lobe was diffuse (a zero continuation otherwise, still counted as a sample). The
  specular lobe toward the camera is left out because a cell is read from every direction; with it,
  glossy cells held highlights and mirror images that cache resampling fed back. Without the
  primary, a path whose first bounce escapes to the sky contributes nothing at all.
  The NEE cache sample of the primary is taken later, in the Integrate NEE pass, and never reaches a
  cell. So an emissive surface that the first bounce of an update path hits counts in full there,
  without the MIS weight the query path gives it.
- A first bounce that escapes to the sky is re-sampled from a cosine lobe about the primary normal
  (`rtx.sharc.updateSkyRetries`), so the update budget lands on geometry more often outdoors. What a
  cell stores does not depend on how a ray reached it, so this changes which cells receive samples,
  not what they hold.

**Resolve.** A compute pass runs one thread per cache slot, turning accumulated samples into
readable cells and evicting entries unobserved for `rtx.sharc.staleFrames` frames. It costs the same
every frame whether or not the slots hold anything, which is why `rtx.sharc.capacityLog2` is a
performance setting and not only a memory one.

**Query.** The full-resolution indirect pass, compiled as a SHARC query variant, checks the cache at
each eligible vertex. A hit adds the cached radiance through the ordinary path throughput and ends
the path; a miss continues tracing normally.

### The query in two passes

Where the query runs as a compute shader, `rtx.integrateIndirect.splitSharcQuery` (off by default, in the developer
menu's SHARC section as "Look Up The Cache In A Separate Pass") runs it as two dispatches. The query shader holds light
sampling, the shadow ray and the continuation ray, so it needs more registers than an AMD GPU has for a wave, also for
a pixel whose ray ends in the sky or in the cache. The two passes keep those pixels out of it:

1. The cache pass (`integrator_indirect_cache_pass.slangh`) traces the first indirect segment of every pixel. It
   finishes the pixel when the segment ends in the sky or at a surface the cache answers for. It writes and counts
   nothing for any other pixel and adds it to a list (`integrate_indirect_split.h`).
2. The query shader of the frame runs over the list with an indirect dispatch. It starts those pixels over from the same
   inputs, so their first segment is traced twice.

A pixel takes the same random numbers and gets the same value on either way, apart from rounding in the last bits, and
the cache counters count it once. The cache pass leaves everything to the query shader that could lead to another
result:

| First segment | Cache pass |
|---|---|
| Starts inside a medium, or on a displaced surface that shadows its indirect light | Left, without tracing |
| Misses, and no particle, decal or blended surface lies along the ray | Finished with the sky |
| Meets a particle, a decal or another blended surface on the way | Left |
| Hits glass or a portal | Left |
| Hits a cutout or a blended surface | Left, except a cutout that `rtx.ptPerformance.indirectAlphaAsOpaque` takes as solid at that distance |
| Hits an emissive surface or a ray traced render target | Left |
| Hits a surface that a clip plane or the view distance removes | Left |
| Hits an opaque surface that the cache refuses or has no cell for | Left |
| Hits an opaque surface with a valid cell | Finished with the cell |

One cache pass serves every query shader, also those with displacement and with material layers, because none of these
change a surface it finishes. A frame runs the query in one dispatch when a debug view or
`rtx.alphaBake.softwareOmmCounters` is on, when the list could need more groups than the GPU dispatches, when the list
cannot be allocated, and while the cache pass compiles. The `[IntegrateIndirect]` log line then says
`query=not split` with the reason, and `query=split` otherwise.

The list takes 4 bytes per rendered pixel, 14 MiB at 2560x1440. In `[PerfGpu]`, `IndirectCachePass` is the first pass
and `IndirectIntegration` the second, and their sum is what `IndirectIntegration` is without the option. `[SceneStats]`
shows the share of the pixels left to the query shader as `splitQueryLeft=`, in percent. The option saves time only when
that share is low enough to pay for tracing the first segment of those pixels twice.

## What a cell can represent

A cell holds one non-directional radiance value, which is the source of most of the tuning surface:

- **Eligibility.** As upstream, any vertex is cached unless it is brighter than
  `rtx.sharc.maxEmissiveLuminance` (or reached by a specular lobe while
  `rtx.sharc.allowSpecularPaths` is off). The cache holds reflected light and the path adds emission
  separately, which is why emissive surfaces are excluded. Lookups accept a cell from its first
  sample; `rtx.sharc.minSampleCount` applies to the deposit ceiling and the resolve only.
- **Lobe footprint.** A path arriving by a specular lobe is served only once that lobe has spread
  wider than the cell, tested against the length of the whole segment. This is what keeps an
  isotropic cell out of a narrow reflection, and it is tested instead of, not in addition to, a
  stricter roughness floor on the receiving surface.
- **Update roughness clamp.** `rtx.sharc.updateRoughnessClamp` roughens a material during the update
  pass only. On a glossy surface every update path arriving from a different direction otherwise
  deposits a different value and the cell mean never settles. It changes what a cell stores, never
  which surfaces qualify, so it is applied after the eligibility test and costs no coverage.
- **Deposit bounds.** A cell is a mean of its samples, so a single outlier is not averaged away,
  only divided by the sample count -- and that count falls with render resolution, because the
  update pass traces one path per tile of the *render* target. `rtx.sharc.maxDepositRatio` bounds a
  deposit against what the cell already holds, with `rtx.sharc.minDepositCeiling` as an absolute
  floor so a cell near black can still brighten. Both take effect live; they bound only values
  written from now on, and existing cells wash out within `rtx.sharc.accumulationFrames` frames.

## Grid density

`rtx.sharc.gridScale` is the SDK `sceneScale` parameter. A cell edge is the distance from the camera
rounded down to a power of two and divided by this value, so cells grow with distance and the
setting behaves as an angle rather than a length: at the default of 50 a cell spans roughly 0.6 to
1.1 degrees of arc anywhere in the scene. Carrying no world units, one value suits any game whatever
its unit convention, which is why it needs no reference to `rtx.sceneScale`.

## Ray portals

Portal space is part of the cache key. Radiance at a point depends on which portal space reached it,
because crossing a portal rewrites the ray mask that feeds the continuation ray, the NEE shadow ray
and the unordered resolve. Keying on it means a vertex reached through a portal occupies its own
cell and can never be read back by a main-space path, which is what makes insertion from portal
space safe and lets portal-only geometry be cached at all. The SDK is not modified for this: each
portal space gets its own band of 128 levels through the SDK's `levelBias` parameter, which moves
the key's level field without changing the cell's position or size, and the resolve sets the bias
per entry so the adjacent-level blend stays inside the band. See `makeSharcParameters` in
`src/dxvk/shaders/rtx/pass/sharc/sharc_bindings.slangh`.

## Cache invalidation

The cache is cleared on a renderer history reset, on a frame discontinuity, and when a setting that
changes the meaning of a stored estimate changes: grid density, capacity, roughness floor, emissive
limit, sample floor, update bounces, the update roughness clamp, or any of the policy flags. Moving
geometry, moving lights and weather changes rely on temporal replacement and stale eviction rather
than on a scene-change detector.

## Requirements and limits

SHARC needs `shaderInt64`, buffer int64 atomics, `shaderFloat16`, 16-bit storage and `rayQuery`. The
mode is removed from the UI on devices without them, and the startup log names the first missing feature. The
graphics presets select SHARC on every GPU vendor that has them. Off NVIDIA, the update and query always run as
compute kernels with inline ray queries, whatever the indirect raytrace mode.

The estimator is a spatial and temporal approximation with finite-depth bias. Sharp reflected
lighting, material detail finer than a cell, and fast lighting changes can show cache bias or lag.

## Debug views

Six views, contiguous at 580-585, all written from the query pass. `rtx.debugKnob.x` selects which
indirect vertex a per-pixel view reports, 0 being the first indirect hit, matching the NRC bounce
views.

| Id  | View | Shows |
|-----|------|-------|
| 580 | SHARC Query Outcome | green hit, red miss, blue too close, yellow footprint too narrow, grey rejected |
| 581 | SHARC Reject Reason | the first failing eligibility term, colour-coded |
| 582 | SHARC Cached Radiance | the radiance read from the cache where a path ended on it |
| 583 | SHARC Termination Bounce | the bounce at which the cache ended the path |
| 584 | SHARC Grid Cells | the hash-coloured cell at the vertex, for reading cell size directly |
| 585 | SHARC Cell Age | R accumulated frames, G stale frames, B sample count |
