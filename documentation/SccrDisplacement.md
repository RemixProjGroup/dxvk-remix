# SCCR displacement

SCCR (Silhouette Curvature-Corrected Cone Relief) is a parallax displacement mode, `rtx.displacement.mode = SCCR`
(value 3), and the default mode. It has two layers:

| Layer | What it does |
|---|---|
| 1. Cone relief | Texture-space POM with relaxed cone stepping and a curvature correction. Every displaced surface in SCCR mode. |
| 2. Shell tracing | An object-space march through prisms between the mesh and an inner offset copy of it, across triangles. It stops the relief from sliding. Primary and PSR G-buffer rays only. Off by default (`rtx.displacement.shell.enable`). |

Outlines are not carved by default: a silhouette keeps the mesh's own outline. With shell tracing and
`rtx.displacement.shell.continueAtExits`, a view ray that leaves the relief again through the mesh surface carries on
into the scene, which carves the outline.

Everything this page marks as opt-in is off by default, so SCCR looks and costs the same as before, with shell tracing
on or off and under every graphics preset, until an option is switched on. There are two groups (see Opt-in changes
and additions):

- changes to shell tracing and the cone maps;
- additions to the look: soft self-shadows, softened steep edges, smoothed wall faces, the wall projection of the
  normal map and the distance fade.

Each has its own option, and one switch turns them all on, with shell tracing: the **Creo Balanced** quality level
(see Quality levels). Picking High, Medium or Low switches them all off again, shell tracing included.

## Layer 1: cone relief

A texture-space parallax march, as in POM, with three changes: relaxed cone maps for the step size, a correction for
the mesh's curvature, and optional world-unit depth.

### Depth across modes

Every mode reads the same material depth, `H = (|displaceIn| + displaceOut) · displacementFactor` (with the in and out
factors), in units of the world size of one texture repeat. With `L` the triangle's world units per UV, the larger of
`|dP/du|` and `|dP/dv|` (the scale `genTangSpace` divides `rawTangent` and `rawBitangent` by), the world depth of the
relief is:

| Mode | UV offset at full depth | World depth |
|---|---|---|
| RaymarchPOM, QuadtreePOM | `v.xy / v.z · H` | `H · L` |
| SCCR layer 1, world-unit depth off (default) | `v.xy / v.z · H` | `H · L` |
| SCCR layer 1, `rtx.displacement.enableWorldUnitDepth` | `v.xy / v.z · H · clamp(R / L, 1/M, M)` | `H · L · clamp(R / L, 1/M, M)` |
| SCCR shell tracing (default) | prisms of depth `D` | `D = H · R` |
| SCCR shell tracing, `rtx.displacement.shell.followWorldUnitDepth` (opt-in) | prisms of depth `D` | `D` = the layer 1 world depth of the triangle the ray enters |

`v` is the view direction in the parallax frame, `R` is `rtx.displacement.referenceWorldUnitsPerUv` and `M` is
`rtx.displacement.maxWorldUnitDepthScale`. The frame's tangents have the UV anisotropy in them, so the result holds for
any view angle and UV rotation or stretch. `scripts/check_pom_depth_mapping.py` checks the table numerically.

So the same depth and factors give the same relief in every mode by default. World-unit depth and shell tracing keep
the relief the same world depth on every surface of a material instead, which equals the other modes only where
`L = R`. Shell tracing needs one depth for neighbouring prisms. While it runs, layer 1 also uses world-unit depth (see
the hand-off in Layer 2, The march).

With `rtx.displacement.shell.followWorldUnitDepth` (opt-in, off by default) shell tracing follows
`enableWorldUnitDepth` like layer 1 does without the shell, so switching the shell on no longer changes the relief
depth. A march then takes one `D` for all the prisms it crosses: the layer 1 world depth of the triangle its ray
enters, so the two layers agree where a pixel is handed over. With world-unit depth on, that `D` is the same on every
triangle of a material (where the clamp does not engage). With it off, `D` changes from triangle to triangle on meshes
whose texture density is uneven (see Known issues).

### Cone maps

`PomConeMapManager` (`rtx_fork_pom_cone_map.cpp`) builds them.

- They are built on the GPU per height texture at load, in SCCR mode only. The derived texture is RG8, or RG16 for 16-bit and
  float sources.
  - R copies the height on every mip.
  - G holds `sqrt(cone ratio)` at mip 0, rounded down so it stays conservative.
  - G = 0 means "take a linear step", which also covers texels not generated yet.
- A material that has a derived texture marks it with the sign bit of its `displaceIn`. Shaders read `abs(displaceIn)`.
- The generator (`pom_cone_generate.comp.slang`) uses:
  - a relaxed near field (radius 2 texels, 4 ray steps per candidate);
  - beyond it, a stackless branch-and-bound search over a max-height pyramid, bounded by
    `b(N) = dist(p, N) / (d(p) − minDepth(N))`.

  That is about 188 reads per texel, against about 4,500 for a 17 × 17 window.
- Coarse cones (one conservative cone per 8 × 8 cell, `pom_cone_coarse.comp.slang`) arrive within a frame of the copy,
  so there is no stretch of purely linear marching while the full map is built in 64 × 64 tiles.
- Results are cached on disk in `rtx-remix/cache/pom_cone`, keyed by the source hash, size, format and generator
  parameters (and the soften and smooth settings below, when one is on).
- **Replacement textures** stream in mip by mip, so by default they get no cone map and are marched in linear steps.
  With `rtx.displacement.coneMap.replacementTextures` (opt-in, off by default; Creo Balanced turns it on) they get one:
  the manager asks for the whole texture, keeps it loaded from then on (its video memory is no longer streamed), and
  makes the map once it has arrived. Until then the material marches the source height in linear steps.
- **Live materials** resolve their height texture only when they are built. While `replacementTextures`,
  `softenSteepEdges` or `smoothWallFaces` is on, they are built again in place when a waited-for height texture has
  loaded, when one of those settings changes, and when the displacement mode changes to or from SCCR. With all three
  off, nothing is built again.
- **Soften steep edges** (`rtx.displacement.coneMap.softenSteepEdges`, off by default) edits the height once, before
  the cones are made: the ground next to a tall, steep edge is raised into a ramp no steeper than `softenMaxAngle` (35
  degrees as rendered), so walls in the relief stop stretching the texture into streaks. The march, cones, shadows and
  shading all read the softened height, at no cost per frame. `softenMinHeight` keeps low edges, `softenCurve` shapes
  the ramp and `softenCut` moves it from the foot of the edge into its top.
- **Smooth wall faces** (`rtx.displacement.coneMap.smoothWallFaces`, off by default) averages the height along walls
  steeper than `smoothWallAngle`, `smoothWallRadius` texels either way, so per-texel grooves down a wall merge into one
  face. It runs after the softening when both are on.
- Both angles are slopes of the relief as rendered. With world-unit depth they need the world size of one UV tile,
  `rtx.displacement.coneMap.worldUnitsPerUv` (0 = the reference density). Changing any of these settings makes every
  cone map again. Both edits reach the height textures that get a cone map, so replacement textures only with
  `replacementTextures` on.

### The march

```
dirUv   = −v.xy / v.z · totalHeight · depthScale
start   = (uv − dirUv · meshDepth, 0)
// first 16 steps (coneSteps):
advance = max(c · gap / (|dirUv| + c), minStep)
// then linear steps of 1/N, N from maxIterations (64)
// refinement: 4 bisections + 1 false-position step, then a final secant
```

- **Step LOD:** no step is shorter than one pixel footprint, from ray-cone gradients along `dirUv`. The march is skipped
  when the total parallax is under 0.25 footprint.
- **World-unit depth** (`rtx.displacement.enableWorldUnitDepth`, off by default): depth × `referenceWorldUnitsPerUv /
  uvToWorld`, clamped to [1/4, 4]. Relief depth then does not scale with a mesh's UV density. See Depth across modes.
- **Curvature correction:** the relief lies on a half-strength Phong patch per triangle (Boubekeur and Alexa 2008).
  - The patch's height and slope fold into the ray as an affine `τ = βt + α`.
  - Its quadratic term becomes a field offset with narrowed cones, `c′ = 1 / (1/c + |∇|)`.
  - The patch moves the relief by at most 0.5 D, and β is clamped to [0.5, 2].
- **Depth offset** (`rtx.displacement.enableDepthOffset`): depth, linear Z and motion vectors are written at the relief
  point, so an upscaler reprojects the displaced surface.
- **Self-shadows** are marched top-down from where the light ray enters the field, which relaxed cones require. The
  result is softened by a ramp, `saturate(1.5 − (texelDepth − hit) / minStep)`. Indirect light uses a coarse version of
  about 2 steps at a footprint mip (`rtx.displacement.indirectShadowSteps`, the `visibilityModePomIndirect` flag).

- **Soft self-shadows** (`rtx.displacement.shadowSoftness`, 0 = off): the angular radius in degrees of a penumbra on
  top of the light's own size. The shadow fades out where the light ray passes the relief by less than this cone, so it
  widens with the occluder's distance and stays sharp at contact.
- **Distance fade** (`rtx.displacement.distanceFadeStartPixels` / `distanceFadeEndPixels`, 0 = off): the relief fades to
  flat once the parallax it can show is only a few camera pixels, between the start and the end size. It is measured
  from the camera, so the self-shadows fade alike.
- **Wall projection** (`rtx.displacement.wallProjection`, 0 = off, 3 = on, `sccr_wall_projection.slangh`): steep walls
  in the relief stretch the top-down normal map, so they are lit like flat ground. With this on, a camera hit also reads
  the normal map from its two side views and blends the three by the relief normal's components (triplanar). Colour,
  roughness and metallic keep the top-down read. It costs two more height reads and up to two more normal map reads per
  camera hit, on plain SCCR and shell pixels; other rays are not affected.

`SharedTextureCoord` is RGBA32F so the self-shadow passes get the primary march's frame: xy holds the texture
coordinates, z the UV-to-world scale and w the packed triangle normal, or a shell marker for shell pixels. With
`shell.followWorldUnitDepth`, z of a shell pixel is the density of the triangle the march entered, which set its depth
`D`, so the self-shadows and the wall projection rebuild that same depth.

Against the stock modes:
- RaymarchPOM samples LOD 0 linearly.
- QuadtreePOM needs max-filtered mips, which most game height maps do not have.

### The artefact layer 2 fixes: relief sliding

At larger depths the relief slides across the surface as the camera moves. Rotation alone does not show it. The cause
is POM's flat-plane assumption: a deep march reads UVs that belong to neighbouring triangles, which face other ways and
may sit across UV seams. The per-triangle stable frame (`rtx.displacement.enableStableFrame`) does not fix it and is off
by default.

## Layer 2: shell tracing

Shell tracing replaces the texture-space march with a march in object space, through the volume between each triangle
and an inner, offset copy of it. Neighbouring triangles share their prism sides exactly, so the march walks from
triangle to triangle and the relief stays put on the mesh.

### Per-mesh shell data

`SccrShellManager` (`rtx_fork_sccr_shell.cpp`) builds the data once per mesh on the GPU in five compute phases
(`sccr_shell_adjacency.comp.slang`). It caches the buffers by position and index hash, gives each one its own bindless
slot, and writes that slot into each surface record (`Surface.shellBufferIndex`, data15.w) every frame. Buffer layout
version 3:

| Range | Content |
|---|---|
| 4 dwords | Header: triangle count T, vertex count V, flags (version in bits 0-7, weld mode in bits 8-11, problem flags from bit 16), depth-limit scale. |
| 3T words | Neighbour per edge: triangle in bits 0-29, its edge slot in bits 30-31. Boundary kinds: `0xFFFFFFFF` open, `0x3FFFFFFF` non-manifold, `0x7FFFFFFF` flipped winding, `0xBFFFFFFF` degenerate direction. |
| 2V words | Word 0: the welded direction, octahedral 16 + 16-bit snorm, pointing out of the mesh. Word 1: two fold-guard depth limits (a half float in bits 0-15 for orientation +1, a shortened half in bits 20-31 for −1) and flags in bits 16-19. |
| V words | The welded id: the lowest vertex index at that position. |

- **Welding:** by exact float bits (−0 counts as +0), or on a grid of `weldEpsilon` × the bounding diagonal. Welded
  directions are angle-weighted sums of face normals, accumulated with fixed-point atomics.
- **Fold guard:** per corner, the prism's validity in depth is the quadratic `q(d) = A − B·d + C·d²`. The limit is the
  smallest positive root at which q has lost 75 % of its value. It keeps thin parts and sharp corners from folding the
  inner shell through itself.
- **Size:** about 12 bytes per triangle plus 12 per vertex, capped by `rtx.displacement.shell.maxMB`.
- **Excluded:** skinned and vertex-animated meshes keep layer 1.

### Prisms

```
X(b, h) = Σᵢ bᵢ · (pᵢ − h · sᵢ)
sᵢ = welded direction · D / |M nᵢ|, capped by the fold limit
D  = (|displaceIn| + displaceOut) · referenceWorldUnitsPerUv     // one world depth per material
     // with shell.followWorldUnitDepth: layer 1's world depth on the triangle the ray enters, one depth per march
// h = 0: the mesh triangle; h = 1: the inner triangle.
// Prism sides are bilinear patches, shared exactly by neighbours.
```

### The march

`sccrShellResolve` (`sccr_shell_march.slangh`) runs in `resolveVertex` for primary and PSR hits.

- **Frame:** object space, with an unnormalised direction, so t stays the world distance along the ray. The march
  starts at the hit's barycentrics on h = 0, oriented by the hit triangle's facing.
- **Each step** inverts the prism map with a Newton solve of the 3 × 3 system by Cramer's rule.
  - At most 3 iterations, warm-started. Converged at 1e-5, accepted at 1e-3.
  - The inverse Jacobian gives `(db₁/dt, db₂/dt, dh/dt)`.
- **Step size** is the smallest of:
  - a cone step `gap / (1.25 · (max(a, 0) + b/c))`, or a linear step of 1/N in h once the cone steps run out;
  - 0.5 × the shortest edge;
  - the linearised prism exit × 1.001.

  The step-LOD floor sets the minimum.
- **Crossing triangles:** leaving through a side moves the march into the welded neighbour, with barycentrics carried
  over. Each crossing restarts the cone steps. Refinement (bisection plus false position) stays within one prism.
  Budgets: 32 prisms, 128 steps.
- **On a hit**, the surface interaction is re-framed to the triangle the hit lies in: normal, tangents, UV density,
  gradients.
- **On any other outcome** (leaving the shell, a mesh boundary, a budget limit, a failed solve), the pixel falls back to
  layer 1 at the original hit.
- **Hand-off to layer 1** also happens beyond `rtx.displacement.shell.maxDistance` (2,000 world units), and where D
  covers less than a pixel (`rtx.displacement.shell.minDepthPixels`, 1).
- While shell tracing runs, layer 1 ignores the zero plane and always uses world-unit depth, so the two layers agree at
  the hand-off. With `shell.followWorldUnitDepth` both follow `enableWorldUnitDepth` instead and take their depth from
  one function (`sccrWorldDepth`), so they agree as well.

The opt-in changes to the march are all off by default; the Creo Balanced quality level turns them on together (see
Quality levels):

- **Grazing steps** (`rtx.displacement.shell.grazingMaxSteps`, 0 = off; Creo Balanced: 128): below
  `rtx.displacement.shell.grazingAngle` (20 degrees above the surface) the step budget rises linearly from `maxSteps`
  towards `grazingMaxSteps`: views along the surface need the most steps and cover few pixels. It only acts where
  `grazingMaxSteps` is above `maxSteps`.
- **Leaving the relief** (`rtx.displacement.shell.continueAtExits`, off; Creo Balanced: on): where the ray leaves
  through the top of the shell again (an outline or a ridge seen at a low angle), or past an open edge of the mesh that
  no other mesh continues (a short probe ray checks), the view ray carries on into the scene from the exit point. The
  outline is then carved and what lies behind shows. A march that runs out of steps while rising close to the top
  counts as such an exit. It costs one more ray interaction on those pixels, and never applies on the resolve loop's
  last interaction.
- **A larger pixel hand-off** (`rtx.displacement.shell.minDepthPixels`, 1; Creo Balanced: 8): layer 1 takes relief
  whose depth covers fewer pixel footprints than this, where the two look the same.
- **Flat skip** (`rtx.displacement.shell.flatSkipMaxErrorPixels`, 0 = off; Creo Balanced: 1 pixel): layer 1 also takes the pixels on
  which its relief would lie within that many pixels of the shell's. The error is estimated per pixel as the relief
  depth in pixels × the sine of the largest angle between two of the triangle's corner shell directions × how far the
  ray travels sideways under the surface, relative to the triangle's size. It is an upper bound, and it grows with
  distance and for views from above by itself, so it needs no view-angle or distance settings.
  - `flatSkipShellFrame` (on): layer 1 on such a pixel extends the relief along the shell's direction at the hit
    instead of the face normal, so it matches the shell there. With it off, the tilt of the shell directions against
    the face counts in full towards the error.
  - `flatSkipShadows` (on): such a pixel keeps the shell's self-shadows, marched from the layer 1 relief point.
- **Distortion limit** (`rtx.displacement.shell.distortionLimit`, 0 or 1 = off; Creo Balanced: 1.2): where an edge of a triangle's
  inner shell is longer or shorter than the triangle's own edge by more than this factor, or the inner triangle turns
  over, layer 1 runs instead: the shell's spreading directions would smear the texture there (bumpy scans with relief
  as deep as their bumps are wide). It does not apply below `distortionKeepAngle` (20 degrees; Creo Balanced: 0), so
  silhouettes stay carved, nor on triangles with an open mesh edge.
- **Depth follows the world-unit option** (`rtx.displacement.shell.followWorldUnitDepth`, off; Creo Balanced: on): see
  Depth across modes.

### Shell self-shadows

- Direct light marches outward from the relief point through the same prisms, at most 4
  (`rtx.displacement.shell.maxShadowPrisms`).
- It takes linear steps, since relaxed cones are not safe for an outward march. When every cone in the scene is
  conservative (coarse-only quality, or generation without a ray walk), it may cone-step.
- An exit or a budget limit counts as lit.
- The scene's shadow ray then starts at the shell exit, lifted by the ray offset along that triangle's normal, so it
  does not hit the base mesh it started under.
- The march starts from the carved point at the view march's depth `D`. With `shell.followWorldUnitDepth` that is the
  depth of the triangle the view ray entered, also where the carved point lies in another triangle, so the shadow depth
  does not jump at triangle seams on meshes with uneven texture density.

## Quality levels

`SccrShellManager::setQualityLevel` sets the march budgets as one level. The graphics presets call it (Ultra and High:
High, Medium: Medium, Low: Low), and the SCCR block of the Displacement settings has an SCCR Quality combo with the
same three levels and Creo Balanced.

| Level | Shell steps | Shell prisms | Shadow prisms | Cone steps | Binary steps | Shadow cone steps | Indirect shadow steps | Hand-off | Step LOD scale |
|---|---|---|---|---|---|---|---|---|---|
| High (code defaults) | 128 | 32 | 4 | 16 | 5 | 8 | 2 | 2000 | 1.0 |
| Medium | 96 | 24 | 3 | 12 | 4 | 6 | 1 | 1500 | 0.75 |
| Low | 64 | 16 | 2 | 8 | 3 | 4 | 1 | 1000 | 0.5 |
| Creo Balanced | 32 | 24 | 3 | 12 | 4 | 6 | 1 | 3500 | 0.75 |

Medium and Low have not been measured. The hand-off is in world units at the default
`referenceWorldUnitsPerUv` (256) and scales with it.

High, Medium and Low are the levels as they were: they set the budgets above and leave every opt-in option off.

**Creo Balanced** is the one switch for everything this page marks as opt-in: the whole look we tuned, with shell
tracing. Picked in the SCCR Quality combo it sets the budgets above (Medium's march at 32 shell steps, the shell out to
3,500 units) and:

| Option | Default (High, Medium, Low) | Creo Balanced |
|---|---|---|
| `rtx.displacement.shell.enable` | off | on |
| `rtx.displacement.shell.grazingMaxSteps` (`grazingAngle`) | 0, off (20) | 128 (20) |
| `rtx.displacement.shell.continueAtExits` | off | on |
| `rtx.displacement.shell.minDepthPixels` | 1 | 8 |
| `rtx.displacement.shell.flatSkipMaxErrorPixels` (`flatSkipShellFrame`, `flatSkipShadows`) | 0, off (on, on) | 1 (on, on) |
| `rtx.displacement.shell.distortionLimit` (`distortionKeepAngle`) | 0, off (20) | 1.2 (0) |
| `rtx.displacement.shell.followWorldUnitDepth` | off | on |
| `rtx.displacement.coneMap.replacementTextures` | off | on |
| `rtx.displacement.coneMap.softenSteepEdges` (`softenMaxAngle`, `softenMinHeight`, `softenCurve`, `softenCut`) | off (35, 0, 0.7, 0) | on (35, 0, 0.6, 0) |
| `rtx.displacement.coneMap.smoothWallFaces` (`smoothWallAngle`, `smoothWallRadius`) | off (12, 8) | on (12, 4) |
| `rtx.displacement.shadowSoftness` | 0 | 3 |
| `rtx.displacement.wallProjection` | 0 | 3 |
| `rtx.displacement.distanceFadeStartPixels` | 0 (off) | 0 (off) |
| `rtx.displacement.enableStableFrame` | off | on |
| `rtx.displacement.enableWorldUnitDepth` | off | off |

In a terrain test scene with a scanned forest floor, 32 shell steps with the grazing step budget looked the same as 64
and 128 shell steps, at a lower cost. Each option can also be set on its own (the combo then shows Custom).

How the combo writes:

- Picking High, Medium or Low in the combo switches all of it off again: every option in the table that this page
  marks as opt-in goes back to its default, with that level's budgets, and shell tracing and the stable frame are
  switched off (their defaults). `enableWorldUnitDepth` is left as it is. For shell tracing without the Creo options,
  tick SCCR Shell Tracing after picking the level: it then runs exactly as it did before these options existed.
  Note that this is new for the combo: before, a level picked there did not touch `shell.enable`.
- A level picked in the combo also takes effect over values set in a stronger option layer, for example by a host
  through the API: those values are removed for the options the level writes, as the option edit popup does.
- No graphics preset sets Creo Balanced. The graphics presets write the budgets of High, Medium or Low only, never the
  opt-in options, and nothing while Creo Balanced's options are all on: Creo Balanced holds over a restart and a
  graphics preset change until another level is picked in the combo.

## Opt-in changes and additions

Off by default; each one's off value leaves the picture as it was. The changes to shell tracing and the cone maps are
in the table above. The additions to the look, each also usable on its own:

| Addition | Option | Off | A good start |
|---|---|---|---|
| Soft self-shadows | `rtx.displacement.shadowSoftness` | 0 | 3 degrees |
| Distance fade | `rtx.displacement.distanceFadeStartPixels` / `distanceFadeEndPixels` | 0 / 7 | 16 / 7 |
| Wall projection of the normal map | `rtx.displacement.wallProjection` | 0 | 3 |
| Soften steep edges | `rtx.displacement.coneMap.softenSteepEdges` | off | on, 35 degrees, curve 0.6 |
| Smooth wall faces | `rtx.displacement.coneMap.smoothWallFaces` | off | on, 12 degrees, 4 texels |

Shell tracing itself stays off by default (`rtx.displacement.shell.enable`). Switching it on without Creo Balanced or
one of the options above gives shell tracing exactly as it was.

A scene that shows all of them: a terrain mesh of gentle hills with a scanned forest-floor material (roots, bark and
pine needles; 2 m tile, 4 cm in and 4 cm out), a low sun, and the camera half a metre above the ground looking along
it. Roots are the hard case: thin, tall, steep-sided features on flat ground. The SCCR Shell Result debug view shows
which pixels the shell marched, which left through the surface and which layer 1 took over.

## Known issues

- **Uneven texture density.** With world-unit depth off, the depth follows each triangle's UV density. On scans whose
  density changes from triangle to triangle, the relief depth steps at triangle edges. With
  `shell.followWorldUnitDepth` a shell march takes its depth from the triangle the ray enters, and its self-shadows and
  wall projection use that same depth. With world-unit depth on (or shell tracing without `followWorldUnitDepth`), the
  depth is even, but too deep or too shallow for the texture where the scan is stretched.
- **Replacement height textures stay loaded.** With `coneMap.replacementTextures` each replacement height texture is
  kept in video memory at its full size.
- **Colour maps still stretch on steep walls.** The wall projection covers the normal map only. Where softening is off,
  or a wall stays steeper than the soften angle, colour streaks remain.
- **Softening changes the relief itself.** Ramps fill the foot of tall edges, so narrow gaps between tall features fill
  in. `softenMinHeight` and `softenMaxAngle` limit it.
- **The flat skip is an estimate.** On strongly curved triangles a larger step than `flatSkipMaxErrorPixels` can show
  between shell and layer 1 pixels; lower the value there. Flat-skipped pixels still pay for the shell's self-shadows
  unless `flatSkipShadows` is off.
- **The wall projection reaches camera rays only.** Reflections and indirect light see the top-down normal map. Its
  wall steepness uses UV sizes relative to the larger UV axis, so on a tile larger than one world unit per UV walls
  count as steeper.
- **Sharp corners lose depth.** The fold guard makes the relief shallower at sharp convex corners and on small
  features.
- **Shell cost on dense meshes.** Every prism a ray crosses loads three vertices and solves for the point again. Dense
  meshes and grazing views cross the most prisms.
- **Shell tracing limits.** It needs static vertices and texture coordinates from a buffer: skinned or vertex-animated
  meshes, generated texture coordinates, sprite sheets and eyes use layer 1, as does a mesh until its shell data is
  built or when the data would exceed `shell.maxMB`. Every boundary that is not an open mesh edge is a wall:
  non-manifold edges, flipped winding and degenerate directions stop the march.
- **The unit test's CPU copy of the shell march** (`test_sccr_shell_march.cpp`) mirrors the march at the defaults: it
  does not check the grazing step budget, the flat skip, the distortion limit or `followWorldUnitDepth`.

## Cost

Measured on another game's runtime line, RTX 5080 Laptop GPU:
- about +1.9 ms for shell tracing over layer 1 alone in a boulder-heavy view (18.8 against 16.9 ms);
- about +4 ms for SCCR with shell tracing over QuadtreePOM.

## Debug views

| Index | Name |
|---|---|
| 813 | SCCR Cone Ratio |
| 814 | SCCR Cone Error |
| 815 | SCCR World Depth Scale |
| 816 | SCCR Shell Edges |
| 817 | SCCR Shell Steps |
| 818 | SCCR Shell Prisms Crossed |
| 819 | SCCR Shell Result |
| 823 | SCCR Shell Shadow Steps |

## Sources

- `src/dxvk/rtx_render/rtx_fork_pom_cone_map.{h,cpp}`
- `src/dxvk/rtx_render/rtx_fork_sccr_shell.{h,cpp}`
- `src/dxvk/shaders/rtx/concept/surface_material/pom_sccr.slangh`
- `src/dxvk/shaders/rtx/concept/surface_material/sccr_shell.slangh`, `sccr_shell_march.slangh`
- `src/dxvk/shaders/rtx/concept/surface_material/sccr_wall_projection.slangh`
- `src/dxvk/shaders/rtx/concept/surface/surface_interaction_sccr.slangh`
- `src/dxvk/shaders/rtx/pass/pom_cone/`, `src/dxvk/shaders/rtx/pass/sccr_shell/`
- Unit tests: `tests/rtx/unit/test_pom_cone_map.cpp`, `test_sccr_shell.cpp`, `test_sccr_shell_march.cpp`
