// A raster particle's coverage: a soft round sprite, or a streak across velocity-stretched billboards, tested against
// the scene's depth at render resolution (documentation/RasterParticles.md, Occlusion). The output is premultiplied.

#define RASTER_PARTICLES_DRAW
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_draw.h"
#include "rtx/pass/particles/raster_particles_visibility.slangh"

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

  alpha *= rasterParticleSceneVisibility(input.position.xy, input.viewDepth, input.viewDistance, input.softScale,
                                         particleArgs.resolution, particleArgs.jitter.xy, particleArgs.media.w, particleArgs.flags.y != 0, false);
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
