// A raster particle's coverage: a soft round sprite, or a streak across velocity-stretched billboards, tested against
// the scene's depth at render resolution (documentation/RasterParticles.md, Occlusion). The output is premultiplied.

#define RASTER_PARTICLES_DRAW
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_draw.h"

// The shared flags' view model, transmission (PSTR) and reflection (PSRR) bits (GeometryFlags).
static const uint kViewModelFlag = 1 << 2;
static const uint kTransmissionFlag = 1 << 7;
static const uint kReflectionFlag = 1 << 8;

// Returns the share of the render-resolution depth taps around the pixel that lie behind the particle,
// each faded in over the soft distance.
// Returns 0 when the nearest tap is a view model surface and view model pixels hide particles.
// At a reflection or transmission surface (a mirror, glass, a portal) the depth taps hold the surface seen through
// it (documentation/RasterParticles.md, Glass, mirrors and portals). A particle in front of that surface is drawn
// whole. Behind it, it is hidden by a reflection-only surface and tested against the depth seen through glass.
float sceneVisibility(vec2 outputPixel, float viewDepth, float viewDistance, float softScale)
{
  const vec2 renderSize = vec2(particleArgs.resolution.zw);
  const vec2 renderPixel = outputPixel * renderSize / vec2(particleArgs.resolution.xy);
  const ivec2 nearest = clamp(ivec2(renderPixel), ivec2(0), ivec2(renderSize) - 1);
  const uint flags = SharedFlags[nearest];
  if (particleArgs.flags.y != 0 && (flags & kViewModelFlag) != 0)
  {
    return 0.0f;
  }
  if ((flags & (kTransmissionFlag | kReflectionFlag)) != 0 && particleArgs.media.w > 0.0f)
  {
    const float surfaceDistance = AtmosphereForeground[nearest].w * particleArgs.media.w;
    if (surfaceDistance > 0.0f)
    {
      if (viewDistance < surfaceDistance)
      {
        return 1.0f;
      }
      if ((flags & kTransmissionFlag) == 0)
      {
        return 0.0f;
      }
    }
  }

  const ivec2 base = ivec2(floor(renderPixel - 0.5f));
  float visible = 0.0f;
  for (uint i = 0; i < 4; ++i)
  {
    const ivec2 tap = clamp(base + ivec2(i & 1, i >> 1), ivec2(0), ivec2(renderSize) - 1);
    const float sceneDepth = abs(PrimaryLinearViewZ[tap]);
    const float gap = sceneDepth - viewDepth;
    visible += softScale > 0.0f ? saturate(gap * softScale) : (gap > 0.0f ? 1.0f : 0.0f);
  }
  return visible * 0.25f;
}

[shader("fragment")]
float4 main(RasterParticleVertex input) : SV_Target
{
  float alpha = input.color.a;
  if (input.shape.x == RASTER_PARTICLES_FACING_VELOCITY)
  {
    alpha *= (1.0f - input.corner.x * input.corner.x) * (1.0f - pow(abs(input.corner.y), 4.0f));
  }
  else
  {
    const float edge = saturate(1.0f - dot(input.corner, input.corner));
    alpha *= edge * edge;
  }

  alpha *= sceneVisibility(input.position.xy, input.viewDepth, input.viewDistance, input.softScale);
  if (alpha <= 1.0f / 1024.0f)
  {
    discard;
  }

  if (particleArgs.flags.x == RASTER_PARTICLES_DEBUG_VIEW_OVERDRAW)
  {
    return float4(vec3(0.1f, 0.03f, 0.0f) * particleArgs.cameraUp.w, 0.0f);
  }

  const bool additive = (input.shape.y & RASTER_PARTICLES_FLAG_ADDITIVE) != 0;
  return float4(input.color.rgb * alpha, additive ? 0.0f : alpha);
}
