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
emitter it returns before binding anything.

Inside the pass, in order: simulate, spawn, draw.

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

The fragment shader tests the particle's view depth against `m_primaryLinearViewZ` at render resolution, four
taps around the pixel, each faded in over the emitter's soft distance, and averages them. Particles are hidden
at view model pixels (`rtx.rasterParticles.hideAtViewModel`), whose depth is not the world camera's.

### Glass, mirrors and portals

At a pixel whose primary surface is a reflection or transmission surface (PSR: a mirror, glass, a portal), the
depth targets hold the surface seen through it. While the sky provider runs, the geometry resolver also writes
the distance to the PSR surface itself (`m_atmosphereForeground.w`, in km). A particle nearer than that surface
is drawn whole. Behind it, a reflection-only surface (a mirror, a portal) hides it, and a transmission surface
(glass) tests it against the depth seen through the glass. Rain behind glass is not tinted or refracted. Without
the sky provider the PSR surface's distance is not known, and particles are tested against the depth seen through
it.

Rain and snow emitters (`RASTER_PARTICLES_FLAG_PRECIPITATION`) are not drawn while the camera is inside a
medium (under water).

## Media

A particle gets the air and fog the composite gives a blended surface at the same distance: each frame, the
simulate and spawn passes evaluate the sky provider's aerial perspective along the ray to the particle's centre
(`numosAerialPerspectiveAlongRay`: the far field and the height fog, from the composite's own inputs through
`RtxNumos::bindCompositeResources`). The particle's light is multiplied by the transmittance and the in-scatter is
added, so the drawn particle replaces, by its alpha, the in-scatter it covers. Additive particles take only the
transmittance. Particles only read the media. Not included: the sky provider's near-field froxels (the glow of
local lights in the air) and the volumetric (froxel) fog of `rtx.volumetrics`; a particle inside them is drawn
over the in-scatter already in the frame.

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

These parts of the design (`deploy/particle-plan/PLAN.md` in the FO4 workspace) are not built:

- The near-field air and the volumetric (froxel) fog in front of a particle (see Media).
- Glass, mirrors and portals without the sky provider, and the tint of glass (see Glass, mirrors and portals).
- Light beyond the froxel range (a sun and sky light volume). Emitters far from the camera are unlit.
- Motion vectors and depth for dense particles (frame generation, depth of field and motion blur see only the
  scene behind them).
- The typed emitter API, host particle batches, per-particle palette rows and textured particles.
- Positions relative to a render-origin anchor. A render-origin shift is treated like a camera cut.
