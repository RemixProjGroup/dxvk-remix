// A host particle's coverage: its texture times its vertex colour, tested against the scene's depth at render
// resolution with a soft fade (documentation/RasterParticles.md, Host particle batches). The output is premultiplied.
// The froxel radiance cache, the sky's visibility and the haze v3 near field are read here, at every pixel
// (raster_particles_host_air.slangh).

#define RASTER_PARTICLES_DRAW
#define RASTER_PARTICLES_HOST
#define RASTER_PARTICLES_HOST_PIXEL_LIGHT
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_draw.h"
#include "rtx/pass/particles/raster_particles_host_draw.h"
#include "rtx/pass/particles/raster_particles_visibility.slangh"
#include "rtx/pass/particles/raster_particles_host_air.slangh"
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
                                         hostArgs.resolution, hostArgs.exposure.yz, hostArgs.media.w, hostArgs.counts.z != 0, hideBehindPsr);
  if (alpha <= 1.0f / 1024.0f)
  {
    discard;
  }

  if (hostArgs.counts.y == RASTER_PARTICLES_DEBUG_VIEW_OVERDRAW)
  {
    return float4(vec3(0.1f, 0.03f, 0.0f) * hostArgs.exposure.x, 0.0f);
  }

  vec3 light = input.emission;
  if (any(input.sky > vec3(0.0f)))
  {
    light += input.sky * rasterHostSkyVisibility(input.world);
  }
  if (hostArgs.cameraPosition.w != 0.0f && (hostDraw.flags & RASTER_HOST_PARTICLES_FLAG_UNLIT) == 0)
  {
    light += rasterHostFroxelLight(input.world) * input.transmittance;
  }

  // The haze v3 near field in front of the particle, over the air the corners carry behind it (the lamp glow is part of
  // the near field's in-scatter).
  const bool additive = (hostDraw.flags & RASTER_HOST_PARTICLES_FLAG_ADDITIVE) != 0;
  vec3 inScatter = input.inScatter;
  if (rasterHostAirPerPixel())
  {
    vec3 nearTransmittance;
    const vec3 nearInScatter =
      rasterHostNearAir(input.world, input.position.xy / vec2(hostArgs.resolution.xy), nearTransmittance);
    light *= nearTransmittance;
    inScatter = additive ? vec3(0.0f) : nearInScatter * hostArgs.media.y + input.glow + nearTransmittance * inScatter;
  }

  const vec3 radiance = albedo.rgb * light + inScatter;
  return float4(radiance * alpha, additive ? 0.0f : alpha);
}
