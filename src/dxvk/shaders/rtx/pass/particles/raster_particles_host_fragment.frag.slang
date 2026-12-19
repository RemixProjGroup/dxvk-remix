// A host particle's coverage: its texture times its vertex colour, tested against the scene's depth at render
// resolution with a soft fade (documentation/RasterParticles.md, Host particle batches). The output is premultiplied.

#define RASTER_PARTICLES_DRAW
#define RASTER_PARTICLES_HOST
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_draw.h"
#include "rtx/pass/particles/raster_particles_host_draw.h"
#include "rtx/pass/particles/raster_particles_visibility.slangh"
#include "rtx/utility/color.slangh"

[shader("fragment")]
float4 main(RasterHostParticleVertexOutput input) : SV_Target
{
  // The albedo is linearized after the vertex colour multiplies it, as the path tracer does for its particles.
  vec4 albedo = HostTexture.Sample(input.texcoord) * input.color;
  if ((hostDraw.flags & RASTER_HOST_PARTICLES_FLAG_TEXTURE_LINEAR) == 0)
  {
    albedo.rgb = gammaToLinear(albedo.rgb);
  }
  float alpha = albedo.a;
  if (alpha <= 1.0f / 1024.0f)
  {
    discard;
  }

  const bool hideBehindPsr = (hostDraw.flags & RASTER_HOST_PARTICLES_FLAG_HIDE_BEHIND_PSR) != 0;
  alpha *= rasterParticleSceneVisibility(input.position.xy, input.distances.x, input.distances.y, hostDraw.softScale,
                                         hostArgs.resolution, hostArgs.media.w, hostArgs.counts.z != 0, hideBehindPsr);
  if (alpha <= 1.0f / 1024.0f)
  {
    discard;
  }

  if (hostArgs.counts.y == RASTER_PARTICLES_DEBUG_VIEW_OVERDRAW)
  {
    return float4(vec3(0.1f, 0.03f, 0.0f) * hostArgs.exposure.x, 0.0f);
  }

  const bool additive = (hostDraw.flags & RASTER_HOST_PARTICLES_FLAG_ADDITIVE) != 0;
  const vec3 radiance = albedo.rgb * input.light + (additive ? vec3(0.0f) : input.inScatter);
  return float4(radiance * alpha, additive ? 0.0f : alpha);
}
