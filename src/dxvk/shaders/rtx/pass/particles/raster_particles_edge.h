#pragma once

// The scene test's mapping and edge helpers (documentation/RasterParticles.md, Occlusion), shared with the unit tests.

#ifdef __cplusplus
#define RASTER_PARTICLES_INLINE inline
#else
#define RASTER_PARTICLES_INLINE
#endif

// How much steeper than bilinear the visibility changes across a silhouette (rasterParticleSharpenEdge).
static const float kRasterParticleEdgeSharpness = 2.0f;

// Returns the render-resolution pixel coordinate, pixel centres at integers, that saw the scene point at an output
// coordinate. The render targets are traced with the camera jitter, in render pixels (RtCamera::getJittering), and
// the upscaled output the particles are drawn on is not: a scene point at unjittered render coordinate u lands at
// u + jitter in the traced image.
RASTER_PARTICLES_INLINE float rasterParticleRenderCoordinate(float outputCoordinate, float outputSize, float renderSize,
                                                             float jitter)
{
  return outputCoordinate * renderSize / outputSize - 0.5f + jitter;
}

// Returns the visibility with its change across a silhouette made steeper about the middle, between the lowest and
// highest of the four taps it was interpolated from. The upscaled image's edges are sharper than one render pixel, and
// a full bilinear ramp leaves a thin band beside them where a particle is partly missing (or partly drawn).
// Returns the visibility unchanged where the taps agree, so soft fades inside a surface keep their shape.
RASTER_PARTICLES_INLINE float rasterParticleSharpenEdge(float visible, float lowest, float highest)
{
  const float range = highest - lowest;
  if (!(range > 0.0f))
  {
    return visible;
  }
  float t = ((visible - lowest) / range - 0.5f) * kRasterParticleEdgeSharpness + 0.5f;
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  return lowest + range * t;
}

#undef RASTER_PARTICLES_INLINE
