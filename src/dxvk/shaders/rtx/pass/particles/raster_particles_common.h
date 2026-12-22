#pragma once

// The raster particle pass (documentation/RasterParticles.md): the layout the CPU and every pass share.

#include "rtx/pass/common_binding_indices.h"
#include "rtx/utility/shader_types.h"

#define RASTER_PARTICLES_MAX_EMITTERS 64

#define RASTER_PARTICLES_SHAPE_POINT 0
#define RASTER_PARTICLES_SHAPE_BOX 1
#define RASTER_PARTICLES_SHAPE_SPHERE 2
// A box that follows the camera, its centre above the camera by a quarter of its height.
#define RASTER_PARTICLES_SHAPE_CAMERA_VOLUME 3

#define RASTER_PARTICLES_FACING_CAMERA 0
// Stretched along the velocity as the camera sees it, the streak trailing behind.
#define RASTER_PARTICLES_FACING_VELOCITY 1
#define RASTER_PARTICLES_FACING_HORIZONTAL 2

// Spawns under cover are dropped, and particles die where their path meets the scene.
#define RASTER_PARTICLES_FLAG_SHELTER (1 << 0)
#define RASTER_PARTICLES_FLAG_UNLIT (1 << 1)
// Additive particles add their light and hide nothing behind them.
#define RASTER_PARTICLES_FLAG_ADDITIVE (1 << 2)
// Weather: not drawn while the camera is inside a medium (under water).
#define RASTER_PARTICLES_FLAG_PRECIPITATION (1 << 3)
// Lit as a small white diffuse body (snow): the cache's irradiance / pi. Without it, as a scattering medium (rain,
// dust): the cache's phase-function radiance.
#define RASTER_PARTICLES_FLAG_DIFFUSE_LIGHT (1 << 4)

// Slots after the per-emitter counts (indexed by counter slot) in the counter buffer.
#define RASTER_PARTICLES_COUNTER_DROPPED (RASTER_PARTICLES_MAX_EMITTERS + 0)
#define RASTER_PARTICLES_COUNTER_SHELTERED (RASTER_PARTICLES_MAX_EMITTERS + 1)
#define RASTER_PARTICLES_COUNTER_LANDED (RASTER_PARTICLES_MAX_EMITTERS + 2)
#define RASTER_PARTICLES_COUNTER_SIZE (RASTER_PARTICLES_MAX_EMITTERS + 4)

#define RASTER_PARTICLES_DEBUG_VIEW_OFF 0
#define RASTER_PARTICLES_DEBUG_VIEW_OVERDRAW 1

// An emitter as the GPU takes it. Lengths are in world units, directions in world space.
struct RasterParticleEmitterGpu {
  // Emitter space to world, rows. A camera volume uses only the rotation, around its camera-relative centre.
  vec4 transform[3];
  // xyz: half extents (box, camera volume) or the radius in x (sphere).
  vec4 extent;
  // shape, facing, flags, unused
  uvec4 kind;
  // pool offset, capacity, first spawn index, spawns this frame
  uvec4 slice;
  // xyz: base velocity; w: random speed added within the cone.
  vec4 velocity;
  // xyz: cone axis; w: cosine of the cone's half angle.
  vec4 axis;
  // xyz: acceleration; w: drag per second.
  vec4 acceleration;
  // lifetime min, lifetime max, turbulence, streak length in seconds of travel
  vec4 motion;
  // size start, size end, size jitter (0..1), soft depth fade distance
  vec4 size;
  vec4 colorStart;
  vec4 colorEnd;
  // rgb: emitted radiance, pre-exposed; w: unused.
  vec4 emission;
  // x: 1 when the emitter restarts this frame (its live particles are dropped), y: prewarm seconds for its spawns,
  // z: share of the frame behind the particle it shows as refracted light (water drops), w: unused.
  vec4 state;
  // seed, counter slot (kept for the emitter's life), unused, unused
  uvec4 misc;
};

struct RasterParticleArgs {
  // emitters, frame index, pool particles in use, spawns this frame
  uvec4 counts;
  // seconds since the previous frame (scaled), seconds since start, minimum width in output pixels, light gain
  vec4 time;
  // xyz: camera position; w: 1 when a TLAS is bound for shelter rays.
  vec4 cameraPosition;
  // xyz: camera movement since the previous frame; w: 1 when the froxel radiance is valid.
  vec4 cameraDelta;
  vec4 cameraRight;
  vec4 cameraUp;
  // xyz: up axis; w: world units per metre.
  vec4 worldUp;
  // rgb: radiance added to the froxel light, pre-exposed; w: anisotropy of the froxel phase function.
  vec4 ambient;
  // output width, height, render width, height
  uvec4 resolution;
  // debug view, hide at view model pixels, 1 while the host overrides the sky (no air composite), unused
  uvec4 flags;
  // x: 1 when the sky provider's air and fog apply (documentation/RasterParticles.md, Media), y: 1 / its radiance
  // scale (its radiance to this frame's pre-exposed radiance), z: 1 while the camera is inside a medium, w: world
  // units per unit of the PSR surface distance in AtmosphereForeground.w (units per km with the sky provider, 1
  // without it, 0 when it is not known), for the reflection and transmission surfaces.
  vec4 media;
  // xy: the camera jitter in render pixels (rasterParticleRenderCoordinate), zw: unused.
  vec4 jitter;
  RasterParticleEmitterGpu emitters[RASTER_PARTICLES_MAX_EMITTERS];
};

// 64 bytes.
struct RasterParticle {
  // xyz: world position; w: age in seconds.
  vec4 positionAge;
  // xyz: velocity; w: lifetime in seconds.
  vec4 velocityLifetime;
  // size scale, path length left before the scene, seed (an integer below 2^24), palette row (0..1)
  vec4 data;
  // x: radiance rg as halves, y: radiance b as a half, z: share of the sky behind it that is open (float), w: unused.
  uvec4 light;
};

// Host particle batches (remixapi_DrawParticleBatch, documentation/RasterParticles.md, Host particle batches).
// The batch flags are remixapi_ParticleBatchInfo's.
#define RASTER_HOST_PARTICLES_FLAG_UNLIT 0x2u
#define RASTER_HOST_PARTICLES_FLAG_HIDE_BEHIND_PSR 0x10u
// Set by the runtime for REMIXAPI_PARTICLE_BLEND_ADDITIVE.
#define RASTER_HOST_PARTICLES_FLAG_ADDITIVE 0x10000u
// Set by the runtime when the sampler already linearizes the texture (an sRGB format, rtx.linearizeSrgbTextures).
#define RASTER_HOST_PARTICLES_FLAG_TEXTURE_LINEAR 0x20000u

// A host quad corner in world space. 32 bytes.
struct RasterHostParticleVertex {
  // xyz: world position; w: unused.
  vec4 position;
  vec2 texcoord;
  // 0xAARRGGBB
  uint color;
  // The index of its batch in the batch table.
  uint batch;
};

struct RasterHostParticleBatch {
  // rgb: emitted radiance, pre-exposed; w: the share of the sky provider's light it takes.
  vec4 emission;
  // flags (RASTER_HOST_PARTICLES_FLAG_*), unused, unused, unused
  uvec4 kind;
};

struct RasterHostParticleArgs {
  // xyz: camera position; w: 1 when the froxel radiance is valid.
  vec4 cameraPosition;
  // x: 1 when the sky provider's air and fog apply, y: 1 / its radiance scale, z: 1 when its light is valid,
  // w: world units per unit of the PSR surface distance in AtmosphereForeground.w (0 when it is not known).
  vec4 media;
  // output width, height, render width, height
  uvec4 resolution;
  // vertices, debug view, hide at view model pixels, unused
  uvec4 counts;
  // x: this frame's pre-exposure, yz: the camera jitter in render pixels (rasterParticleRenderCoordinate), w: unused.
  vec4 exposure;
};

// Per draw (one batch): push constants.
struct RasterHostParticleDrawArgs {
  uint firstVertex;
  uint flags;
  // 1 / soft fade distance in world units, or 0 for a hard depth test.
  float softScale;
  uint unused;
};

// The light of a host quad corner, two uvec4 of halves. The first: x: sky light rg, y: sky light b and in-scatter r,
// z: in-scatter gb, w: the transmittance to the camera (packHostTransmittance). The second: x: emission rg,
// y: emission b and haze v3 lamp glow r, z: glow gb, w: unused. The sky light, the emission and the in-scatter carry
// the air the corner lays. The froxel radiance, the sky's visibility and the haze v3 near field are read per pixel.

#define RASTER_PARTICLES_BINDING_ARGS 40
#define RASTER_PARTICLES_BINDING_SOURCE 41
#define RASTER_PARTICLES_BINDING_TARGET 42
#define RASTER_PARTICLES_BINDING_SOURCE_COUNTS 43
#define RASTER_PARTICLES_BINDING_TARGET_COUNTS 44
#define RASTER_PARTICLES_BINDING_RADIANCE_Y 45
#define RASTER_PARTICLES_BINDING_RADIANCE_CO_CG 46
#define RASTER_PARTICLES_BINDING_LINEAR_VIEW_Z 47
#define RASTER_PARTICLES_BINDING_SHARED_FLAGS 48
#define RASTER_PARTICLES_BINDING_BACKGROUND 49
#define RASTER_PARTICLES_BINDING_ATMOSPHERE_FOREGROUND 50
#define RASTER_PARTICLES_BINDING_HOST_ARGS 51
#define RASTER_PARTICLES_BINDING_HOST_VERTICES 52
#define RASTER_PARTICLES_BINDING_HOST_BATCHES 53
#define RASTER_PARTICLES_BINDING_HOST_LIGHT 54
#define RASTER_PARTICLES_BINDING_HOST_TEXTURE 55
#define RASTER_PARTICLES_BINDING_PRIMARY_SURFACE_FLAGS 56

#define RASTER_PARTICLES_MIN_BINDING RASTER_PARTICLES_BINDING_ARGS

#if RASTER_PARTICLES_MIN_BINDING <= COMMON_MAX_BINDING
#error "Increase the base index of raster particle bindings to avoid overlap with common bindings!"
#endif
