# Raster Particles

Raster particles are emitters that the runtime simulates on the GPU and draws in linear HDR over the
path-traced frame. They are made for dense, thin, non-emissive effects such as rain and snow, which cost every
ray of the path tracer when they are scene geometry, and which the denoisers and the upscaler smear. They are
not part of the ray-traced scene: they are not seen in reflections, refractions or shadows and light nothing.
Effects that must light the scene stay with the ray-traced particle system (`rtx.particles.*`).

The code is `src/dxvk/rtx_render/rtx_raster_particles.{h,cpp}` and the shaders
`src/dxvk/shaders/rtx/pass/particles/raster_particles_*`. Settings are `rtx.rasterParticles.*`
(see `RtxOptions.md`), in the Remix menu under RTX Volumetrics (Global) > Raster Particles. The emitter
model, the GPU simulation and the billboard shapes follow OpenRemix's particle emitters (see `CREDITS.md`).

## Frame placement

One pass, `RtxRasterParticles::dispatch`, runs after the upscaler, the dust particles and DLSS-NR, and before
the post-processing stack (`rtx_context.cpp`). DLSS-NR comes first because it would denoise the streaks.
Every post effect (bloom, motion blur, depth of field, RemixFx, auto exposure, tone mapping, HDR output) runs
after it and applies to the particles. The pass has its own `[PerfGpu]` stage, `RasterParticles`. With no live
emitter, host batch or game particle draw it returns before binding anything.

Inside the pass, in order: the host batches and the game's own particle draws (gather, light, draw), then the emitters
(simulate, spawn, draw). Rain and snow are drawn over the others.

## Emitters

An emitter has a shape (point, box, sphere, or a camera volume, which is a box that follows the camera with its
centre a quarter of its height above the camera), a spawn rate, a lifetime range, a base velocity with a
random speed inside a cone, an acceleration, drag, turbulence, a size over life, a colour over life, an
emission, a facing (camera, velocity-stretched streak, horizontal) and flags (shelter, unlit, additive).
Lengths are authored in metres and converted with `rtx.sceneScale`. The up axis is the scene's.

Each emitter owns a slice of one particle pool (`rtx.rasterParticles.budget` particles, 64 bytes each) and a
counter slot it keeps for its life. Slices come from a first-fit range allocator. An emitter that finds no
room spawns nothing. A new emitter, a moved slice or a camera cut (the camera moving more than 10 m in a
frame) restarts the emitter. A restarted emitter is prewarmed: it spawns at once the particles a steady state
would hold, at random ages, so rain is already falling after a load.

The rain and snow emitters are camera volumes the runtime owns (see Precipitation). Emitters from a game
through the typed API are not part of this version.

### Simulation

The pool is double-buffered. The simulate pass reads last frame's particles of each emitter, ages and moves
them (velocity, drag, acceleration, a per-particle sway for turbulence), kills those past their lifetime, past
their path length (see Shelter) or outside a camera volume, relights the survivors and appends them to this
frame's slice with an atomic counter. The spawn pass appends this frame's new particles after them. Spawns
past a slice's capacity are dropped and counted. The spawn budget (`rtx.rasterParticles.spawnBudget`) is
shared between emitters in proportion to what they ask for. Prewarm spawns are outside it.

The order of particles within a slice depends on the order of the atomics, so two runs are not bit-identical.

### Shelter

A sheltered emitter (rain and snow while `rtx.rasterParticles.shelter` is on) traces up to two rays per spawn
against this frame's TLAS, opaque, alpha-tested and translucent instances:

- against the fall direction: a spawn with geometry above it is dropped, so no rain falls under a roof or
  indoors;
- along the fall direction, for the particle's whole life: the particle dies where its straight path meets
  the scene, so drops stop at the ground, a roof or a water surface.

Glass roofs and water stop rain. An alpha-tested surface (a rusted metal roof, an awning, foliage) stops it where
its texture is solid and lets it through the holes (`rtx/algorithm/precipitation_cover.slangh`). Alpha-blended
surfaces do not stop it. The cost is bounded by the spawn budget, not by the number of live particles.

## Lighting

A particle's light is evaluated once per frame per particle in the simulate and spawn passes and stored as
three halves. It is the froxel radiance cache (`evalVolumetricNEE`, faded at the grid's faces), which carries
every light with its shadows, so street lamps light the rain near them. It is read without
`rtx.volumetrics.volumetricConsumerGain`: that gain (0.008 with the sky provider) keeps shadowed surfaces from
glowing with the air's light, but a particle is a point in the air. The cache covers the
view frustum up to `rtx.volumetrics.froxelMaxDistanceMeters`; the rain and snow volumes lie inside that
range. A water drop refracts nearly the whole half space behind it, so for rain that light is added
(`rtx.rasterParticles.backgroundLight`, the emitter's `backgroundLight`). It is the sky provider's sky and cloud
radiance on the drop's far side, mixed with a dim ground by the view's elevation. It changes slowly across the
image, with no edge at the horizon, and it follows day and night without settings. Lamps reach
the drop through the cache only. A drop takes the sky only where it is open: each frame it traces one
ray toward the sky it refracts, over three directions in turn (three rays when it spawns), and keeps the blended
result. For the rest it shows the frame around it on screen (five taps: behind, above and to the sides), so a drop
that falls through a hole in a roof is as dark as the room, whatever its size. Without a TLAS it shows the frame only. Without the sky provider, or with the camera
in a medium, the frame (before the particles) around the drop on screen stands in. Snow flakes
do not take it: they would vanish into what is behind them. They are lit as small white diffuse bodies instead (`RASTER_PARTICLES_FLAG_DIFFUSE_LIGHT`: the cache's irradiance / pi, plus the sky provider's sky and cloud
radiance averaged over the upper sky, with the same test of where the sky is open, over five directions), where rain and other scattering particles take the cache's phase-function
radiance.
`rtx.rasterParticles.anisotropy` sets the phase function, `rtx.rasterParticles.ambient` adds a
constant light for scenes whose cache holds no sky light, and `rtx.rasterParticles.lightGain` scales the
result. The radiance is pre-exposed like every other radiance in the frame.

## Drawing

Each pool entry becomes a billboard of six vertices in one draw at output resolution with the unjittered
camera, so every upscaler and the native path share it. Entries past their emitter's live count become
degenerate triangles. A velocity-facing particle is a streak across its motion as the camera sees it,
trailing behind by the distance it travels in `stretch` seconds. A particle narrower than
`rtx.rasterParticles.minWidthPixels` is widened and faded in proportion, so distant ones keep their coverage.

The blend is premultiplied over. An additive particle writes an alpha of 0, so it adds its light and hides
nothing behind it.

### Occlusion

The fragment shader tests the particle's view depth against `m_primaryLinearViewZ` at render resolution, at the
four render pixels around the output pixel, each faded in over the soft distance, and weights them bilinearly
(`raster_particles_visibility.slangh`). The particles draw at output resolution, so the weights make the edges of
the scene in front of them smooth instead of render-resolution steps. Emitters and host batches share this test.

- **Jitter.** The render targets are traced with the camera jitter, and the upscaled image the particles are drawn
  on is not. The four taps are found where the traced image saw the fragment's scene point: the output position
  scaled to render resolution, plus the jitter in render pixels (`rasterParticleRenderCoordinate`,
  `raster_particles_edge.h`). Without it the taps are off by up to half a render pixel, a different way every frame.
- **Silhouettes.** Across an edge of the scene the four taps disagree, and a full bilinear ramp is wider than the
  upscaled image's edge, which leaves a thin band beside a silhouette where a particle is partly missing. The
  interpolated visibility is made twice as steep between the lowest and highest tap (`rasterParticleSharpenEdge`).
  Where the taps agree, inside a surface's soft fade, it is unchanged.
- **View model.** Particles are hidden at view model pixels (`rtx.rasterParticles.hideAtViewModel`): the game
  draws its first-person weapon and hands over its particles, and their depth is not the world camera's. A pixel is
  a view model pixel when the shared flags' view model bit is set, or the primary surface flags' one
  (`m_primarySurfaceFlags`, which motion blur and depth of field read too). The shared flags hold the bit of the
  surface the integrator lights, which at a reflection or transmission pixel (a scope's lens, a polished part of a
  weapon) is the surface seen through it, not the view model. The PSR ray carries the first hit's view model bit
  (`packPSRData`), and the PSR passes keep it in the primary surface flags of the surface they resolve
  (`firstHitViewModel`).

### Glass, mirrors and portals

At a pixel whose primary surface is a reflection or transmission surface (PSR: a mirror, glass, a portal), the
depth targets hold the surface seen through it. The geometry resolver also writes the distance to the PSR
surface itself (`m_atmosphereForeground.w`: in km while the sky provider runs, in world units without it; the
composite without the sky provider does not read it). A particle nearer than that surface is drawn, faded in over
its soft distance in front of the surface. Behind it, a reflection-only surface (a mirror, a portal) hides it, and
a transmission surface (glass, water) tests it against the depth seen through the glass. A host batch with
`REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR` is hidden behind every PSR surface, for particles that a host also
has traced and that would otherwise show twice there. The test is per render pixel, so it only hides a particle
where the surface's distance is known: a pixel without it is tested against its depth, never hidden for its
flags alone. Particles behind glass are not tinted or refracted.

Rain and snow emitters (`RASTER_PARTICLES_FLAG_PRECIPITATION`) are not drawn while the camera is inside a
medium (under water).

## Particles a game draws

The pass can also draw the particles a Direct3D 9 game draws itself, in place of path tracing them. Nothing of such
a draw enters the scene, so it costs no BLAS, no TLAS entry and no any-hit work: one compute dispatch that reads its
vertices, its share of the lighting pass and one draw. In exchange it lights nothing, casts no shadows and is not seen
in reflections (see Reflections below). It is off by default. `rtx.rasterParticles.enable` (rain and snow) does not matter
for it.

### Choosing the draws

`rtx.rasterParticles.taggedParticles`, "Game Particles" in the Raster Particles menu, covers every draw with the
particle category (`rtx.particleTextures`, or the capture's automatic categories):

- **0, Path Traced** (default). No draw is looked at.
- **1, Automatic.** Alpha-blended particles (smoke, dust, steam) are rasterized. Additive ones (fire, sparks, muzzle
  flashes) light the scene, so they stay path traced.
- **2, Rasterize All.** Additive particles are rasterized too, unlit, with the brightness the path tracer gives them
  (`rtx.emissiveBlendOverrideEmissiveIntensity`).

Two texture lists, in the texture tagging menu, choose for single textures:

- `rtx.rasterParticleTextures`, "Particle: Always Rasterize": rasterized in every mode, also without a particle tag.
- `rtx.pathTracedParticleTextures`, "Particle: Always Path Trace": path traced in every mode. It wins over the other list.

All four take effect at the next frame. The raster list selects a draw, but does not make one fit that the pass cannot
draw.

### What stays path traced

A selected draw stays path traced when the pass would draw it wrong. The log names each texture once with the reason,
and the Raster Particles menu counts the textures by reason.

- **Blending:** no blending, premultiplied (`ONE`, `INVSRCALPHA`), colour and multiplicative factors, blend operations
  other than add, and a colour write mask without all of red, green and blue. Additive draws also while
  `rtx.enableEmissiveBlendEmissiveOverride` is off, since they then have no emission.
- **Texture stages** (fixed-function pixel pipeline): anything the runtime's material does not hold. It holds one stage that
  selects, modulates (1x, 2x, 4x) or adds the texture, the diffuse colour and the texture factor, plus one later
  multiplication of the colour by the texture factor. A draw with a pixel shader is read as the path tracer reads it:
  its colour texture, vertex colour and the stage states.
- **Texture coordinates:** generated ones (camera space, sphere map) and projected or three-component transforms.
- **Textures:** none, a cube map or volume, a render target, or an emissive texture, glow or emission from a shader.
- **Geometry:** points and lines, skinned draws, draws with several instances, and vertex formats other than float
  positions, float or half texture coordinates and a D3DCOLOR vertex colour.
- **Tags:** decal, world UI, terrain, water, hair cards, hidden, ignore-alpha and cutout tags, the player model,
  ray portals, particle emitters and textures of the light converter.
- **Cameras:** draws of the sky, the view model and every other camera but the main one.
- **Mods:** a material or mesh replacement. The texture is then path traced until the mods change.
- **Host-marked draws** (`rtx.d3d9v2.perDrawRenderState`).
- **Limits:** draws past 2^18 triangles or 4096 draws in a frame.

A draw found out only on the render thread (a replacement, a camera, a limit) is path traced in the same frame on the scene's
transient lane, so it neither vanishes nor shows twice. When a texture turns to the raster pass, the scene's copies of
its particles go in the same frame. A mesh replacement shows a few frames after its
first draw: until the render thread's answer arrives, the original mesh is path traced.

### Drawing

- **Geometry.** `raster_particles_tagged_gather` reads the draw's own vertex and index buffers on the GPU (triangle lists,
  strips and fans, 16-bit, 32-bit or no indices) and writes world-space corners. Fixed-function and CPU-transformed
  positions come from the vertex buffers with the draw's world matrix. Vertex-shader positions come from the vertex
  capture or world space capture, whose buffer never returns to the CPU. A capture of such a draw is never skipped as unchanged.
- **Light and occlusion.** As for host batches, with a sky light share of 0, as the path tracer gives such particles none. The
  soft fade uses `rtx.particleSoftnessFactor`.
- **Material.** The game's texture, sampler (filter and address modes), texture transform, texture factor, texture stage and
  alpha test, through the path tracer's own code (`legacyTextureOpsApply`), and the first user clip plane. A corner that fails the alpha test
  is discarded also with inverted alpha blending, where the path tracer keeps it opaque.
- **Order.** The game's draws keep the game's order, and so do the triangles within a draw. Host batches are still drawn
  farthest first: each before the first game draw whose centre is known to be nearer, the rest last. The centre of
  a draw whose vertices come from a shader is not known. Rain and snow are drawn over all of them.

### Reflections

`rtx.rasterParticles.taggedParticlesInReflections` (off by default) also path traces a copy of every rasterized draw that only
reflected, refracted and indirect rays see, as described in Particles in reflections. It brings back the cost of building the
particles' acceleration structures every frame and of the rays that cross them. Only camera rays are spared.

### Captures and picking

A USD scene capture writes the objects of the ray traced scene, and picking an object in the menu reads what the camera rays
hit. A rasterized draw is in neither, so it is missing from the capture and a click goes through it. Set
`rtx.rasterParticles.taggedParticles` to 0, and take textures off `rtx.rasterParticleTextures`, before a capture or to pick
such a particle. With `rtx.rasterParticles.taggedParticlesInReflections` on, the capture has the copy, but a click still misses it.

## Host particle batches

A host that simulates its own particles can draw them in this pass instead of submitting them as scene geometry,
with `remixapi_DrawParticleBatch` (`docs/RemixApi.md`, "Host particle batches"). Scene geometry costs every ray
that passes through it: the particles enter the unordered TLAS, each camera ray runs any-hit with a material and a
lighting evaluation per particle it crosses, and their BLASes are rebuilt every frame. A host batch costs one
small compute pass and one draw, whose fragment shader reads the radiance cache and the haze at every pixel. In
exchange its particles are not seen in reflections, refractions or indirect
light, cast nothing, and light nothing. So the API suits smoke, dust, steam and other non-emissive effects, and
emissive effects that must light the scene stay geometry.

- **Submission.** A batch is quads, four corners each (position, texture coordinates, a 0xAARRGGBB colour),
  a texture by hash, a blend mode (alpha or additive), an emission, a soft distance and a sky light share. The
  API copies the corners into world space on the caller's thread (`rtx_host_particles.h`) and leaves out quads
  whose corners all have an alpha of 0. The render thread queues the batch with the frame's instances and
  resolves its texture, tracked so that all its mips stay resident. Every frame's draw takes all batches queued
  since the previous one. A batch whose texture is not loaded or not known is not drawn that frame. Over 2^18
  quads or 4096 batches in a frame, further batches are dropped and counted.
- **Order.** The CPU sorts each batch's quads back to front by the distance of their centres along the view
  direction (stable, so equal depths keep the host's order), unless the batch asks to keep its own order. The
  batches are drawn farthest first by their mean quad depth. Quads of two batches that overlap in depth do not
  interleave, as in a game that draws each particle system on its own. The blend is premultiplied over, as for
  emitters, so one pipeline serves both blend modes.
- **Light.** A particle is lit as the path tracer lights one it resolves with the opacity lighting approximation
  (`resolve.slangh`): the volumetric radiance cache through `evalVolumetricConsumerNEE`, facing the camera, plus,
  for a batch's sky light share, the sky provider's sky light (the lifted view direction and the zenith, averaged)
  times `rtx.particles.skyAmbientScale`. A dark room or a night scene therefore leaves the particles as dark as the
  traced ones. The emission is added, and the air in front of the particle (Media) multiplies the light and adds
  its in-scatter for alpha-blended batches. The fragment shader reads the radiance cache at every pixel, at the
  interpolated world position (`raster_particles_host_air.slangh`): smoke and fog cards are often hundreds of units
  wide, and their corners miss the narrow light cones and shadows inside them, such as a weapon light and the
  weapon's shadow in the smoke in front of the camera. The cache read is two trilinear 3D taps and no rays. The
  sky light is scaled per pixel by the sky visibility the haze froxels traced at that position (froxel aux R, one
  3D tap, while `hazeSkyShadow` is set; otherwise 0 in a sealed interior and 1 elsewhere), so smoke under a bridge,
  an overhang or in a doorway does not take the open sky's light. A compute pass lights each corner with the rest
  (the sky light before its visibility, the emission, and the parts of the air that Media leaves to the corners),
  and that light is interpolated across the quad. The light is multiplied by the texture
  times the vertex colour. That product is linearized with `gammaToLinear` unless the texture has an sRGB format
  (with `rtx.linearizeSrgbTextures`), which is the order the opaque material uses for a traced particle's albedo.
- **Drawing.** One draw per batch, six vertices per quad from a buffer written for the frame, at output
  resolution with the unjittered camera, tested as in Occlusion and Glass, mirrors and portals with the batch's
  soft distance. The debug view (`rtx.rasterParticles.debugView`) shows their overdraw too.
- **The rest of the frame.** As for emitters: drawn after the upscaler and ray reconstruction, so the particles
  are sharp but get no temporal anti-aliasing. They write no depth or motion vectors, so frame generation moves
  them with the scene behind them.

The Raster Particles menu shows the batches and quads drawn in the last frame, the batches waiting for a texture
and the quads dropped over the limits. The host batches draw whether or not `rtx.rasterParticles.enable` is on.

### Particles in reflections

A host can keep the particles of a batch in mirrors, glass and water by also drawing them as scene geometry that
only secondary rays see: the same quads in a mesh, drawn with `remixapi_InstanceInfoRayVisibilityEXT` and
`REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY`, while the batch carries
`REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR`. On screen the batch draws them; behind a PSR surface the batch is
hidden (where the surface's distance is known) and the reflected or refracted ray finds the traced copy.

- **Masks.** Camera rays walk the unordered TLAS with the `_GEOMETRY` mask bits, PSR and indirect rays with the
  `_INTERSECTION_PRIMITIVE` bits while `rtx.enableBillboardOrientationCorrection` is on (`resolve.slangh`). After
  the billboard step, a flagged instance loses its `_GEOMETRY` bits (`secondary_rays` in `rtx_host_particles.h`,
  `InstanceManager::applySecondaryRaysOnly`). The camera-ray passes (the G-buffer's unordered walk, the deferred
  unordered particle kernel and the decal prepare) never see it. PSR and indirect rays cannot be told apart by mask,
  so indirect rays (probabilistic, `rtx.enableUnorderedResolveInIndirectRays`) see it too.
- **Billboards.** When every quad qualifies as an intersection billboard (square within 1.5, rectangular, in the
  camera's view plane, quads as triangles (0, 1, 2) and (0, 2, 3)), the triangle instance ends at mask 0 and builds
  no BLAS, and PSR rays hit the procedural billboards only. A flagged mesh may use 32-bit indices (the only kind
  `remixapi_CreateMesh` makes) while it has at most 65536 vertices; unflagged meshes keep the 16-bit rule. A
  zero-area quad (padding), a long quad or one that does not face the view plane makes the whole instance fall back
  to triangles, which PSR and indirect rays then hit; the log says once why.
- **Fallbacks.** With `rtx.enableBillboardOrientationCorrection` off, `rtx.useIntersectionBillboardsOnPrimaryRays`
  on or `rtx.enableSeparateUnorderedApproximations` off, the mask split does not exist, and a flagged instance is
  hidden instead (no reflections, as without the flag; one log line). So are flagged instances that are not
  alpha-blended particles and the player model's or view model's. Behind a ray portal a camera ray uses the PSR
  masks and sees the traced copy.
- **Step cap.** The PSR passes share the camera rays' limit of 128 unordered hits per ray. A ray reflected into
  thick smoke can cross that many cards, each with a material and lighting evaluation.
  `rtx.unorderedResolve.psrMaxSteps` (default 128, no change) caps them; 32 matches the indirect rays' limit and
  keeps reflected smoke cheap, and past about 32 overlapping cards the smoke is nearly opaque. It also caps decals
  seen in PSR. A runtime constant, no shader variant.
- **Opacity micromaps.** A flagged instance never gets an opacity micromap
  (`OpacityMicromapManager::calculateInstanceUsesOpacityMicromap`): it is seen only blurred, in reflections and
  indirect light, where the micromap's memory and bake time buy little. A copy that falls back to triangles runs
  its any-hit shader on every card it crosses, up to the step cap below.
- **Look.** The traced copy goes through the path tracer and ray reconstruction (weighted blended OIT, softer),
  while the batch is drawn sharp after the upscaler with a sorted over blend, so reflected smoke can look a little
  softer and differ slightly in density.

## Media

A particle gets the air and haze the composite gives a surface at the same distance (`rasterParticleAir`,
`raster_particles_light.slangh`). Each frame the simulate and spawn passes evaluate it at each emitter particle's
centre. The point is projected into the render-resolution pixel it is seen in (clamped to the screen), and the
composite's own functions run for that pixel's ray at the point's distance, from the composite's inputs
(`RtxNumos::bindCompositeResources`):

- under `rtx.atmosphere.hazeMode` v3 or reference, NUMOS's haze composite (`numosApplyHaze`): the near-field haze
  froxels, the glow of local lights in the air, and the fog and far field beyond the froxel range;
- under the legacy aerial perspective, `numosEvaluateAir` and `numosApplyAir`: the near-field froxels, the local
  light glow, the height fog and the far field.

The particle's light is multiplied by the transmittance and the in-scatter is added, so the drawn particle replaces,
by its alpha, the in-scatter it covers, and a distant plume fades into the haze as the buildings around it do.
Additive particles take only the transmittance. A point behind the camera, or a frame without the near field,
falls back to the far field and fog along the ray (`numosAerialPerspectiveAlongRay`). Nothing is applied while the
camera is inside a medium, or while the host overrides the sky, as in the composite. Particles only read the media.

Host particles take the haze v3 near field at every pixel, in the fragment shader (`rasterHostNearAir`,
`raster_particles_host_air.slangh`), at the interpolated world position: one trilinear tap of the integrated near
field at the particle's slice (in-scatter, and the residual optical depth added to the mean medium's) gives its
in-scatter and transmittance. A large fog card near the camera would otherwise take the haze of its corners, and a
corner behind the camera or off screen reads the far field alone or the wrong pixel's froxels, so the card cut
through the haze. The composite's partial-slice extrapolation (two more slices) is left out, and so is everything
past the froxel range: smoke is drawn with heavy overdraw, and the whole composite in the fragment shader cost
frames. The host light pass evaluates the rest at each corner (`rasterHostFarAir`): the fog beyond the range and the
far field, with their far-sun visibility, which the fragment shader lays behind the near field
(near in-scatter + near transmittance x far in-scatter), and the lamp glow in the air (`hazeGlow`, a loop over a
screen tile's lamps with several taps each), which it adds to the near field's in-scatter. A corner behind the
camera takes no glow and no far air. Under the legacy aerial perspective, or without the near field, the host light
pass evaluates all of the air at each corner as for emitters.

Not included: the volumetric (froxel) fog of `rtx.volumetrics`. The composite marches the froxel grid along each
ray for it (a quarter of the depth slices, with a density lookup and three 3D taps per step), too costly per
particle pixel. A particle inside that fog is drawn over the in-scatter already in the frame, and a traced particle,
which the composite marches to, is fogged more than a raster one.

## Precipitation

The rain and snow amounts (0..1) come from, in order:

1. the game value `__precip.amount` (`rain snow`), when a game sets it;
2. otherwise the sky provider's weather presets (`weather.rain`, `weather.snow`), blended like the sky
   (`NumosWeather::precipitation`);
3. plus `rtx.rasterParticles.rain` and `.snow`, which add to the weather's amount.

The sum is clamped to 1 and multiplied by `__precip.scale` (0 indoors). `__precip.wind` adds a wind velocity
and `__precip.timeScale` scales the simulation time. [`RemixPrecipAPI.md`](RemixPrecipAPI.md) lists the keys.
The rain rate, opacity, speed and streak length and the snow rate and opacity are options.

An emitter whose amount drops to 0 keeps its slice until its last particles are gone, so rain stops falling
rather than vanishing.

## Not handled yet

Not built yet:

- The volumetric (froxel) fog of `rtx.volumetrics` in front of a particle (see Media).
- The tint of glass (see Glass, mirrors and portals).
- Light beyond the froxel range (a sun and sky light volume). Emitters far from the camera are unlit.
- Motion vectors and depth for dense particles (frame generation, depth of field and motion blur see only the
  scene behind them).
- The typed emitter API, per-particle palette rows and textured emitter particles.
- Positions relative to a render-origin anchor. A render-origin shift is treated like a camera cut.
