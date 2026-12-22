// Lights the corners of this frame's host particle quads, as the path tracer lights a particle it resolves with the
// opacity lighting approximation (documentation/RasterParticles.md, Host particle batches). One thread per corner.
// The froxel radiance cache, the sky's visibility and the haze v3 near field are read per pixel
// (raster_particles_host_air.slangh). A corner carries the rest: the sky's light before its visibility, the emission,
// the lamp glow and the air the fragment shader does not lay.

#define RASTER_PARTICLES_HOST
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_light.slangh"
#include "rtx/pass/particles/raster_particles_host_air.slangh"

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint threadIndex : SV_DispatchThreadID)
{
  if (threadIndex >= hostArgs.counts.x)
  {
    return;
  }

  const RasterHostParticleVertex v = HostVertices[threadIndex];
  const RasterHostParticleBatch batch = HostBatches[v.batch];
  const vec3 position = v.position.xyz;
  const vec3 toParticle = position - hostArgs.cameraPosition.xyz;
  const float distance = length(toParticle);
  const vec3 viewDirection = distance > 0.0f ? toParticle / distance : vec3(0.0f, 0.0f, 1.0f);

  vec3 sky = vec3(0.0f);
  if ((batch.kind.x & RASTER_HOST_PARTICLES_FLAG_UNLIT) == 0)
  {
    // The sky provider's light: the view direction lifted a little above the horizon and the zenith, averaged.
    if (batch.emission.w > 0.0f && hostArgs.media.z != 0.0f)
    {
      vec3 view = worldToAtmosphereYUp(viewDirection, skyArgs.isZUp != 0u, skyArgs.flipUpAxis != 0u);
      view = normalize(view + vec3(0.0f, max(0.05f - view.y, 0.0f), 0.0f));
      const vec3 ambient =
        sampleSkyAmbientForVolume(view, skyArgs, AtmosphereSkyViewLut, AtmosphereCloudSkyTransmittanceLut, AtmosphereSkyViewSampler) +
        sampleSkyAmbientForVolume(vec3(0.0f, 1.0f, 0.0f), skyArgs, AtmosphereSkyViewLut, AtmosphereCloudSkyTransmittanceLut,
                                  AtmosphereSkyViewSampler);
      sky = ambient * (0.5f * hostArgs.media.y * batch.emission.w);
    }
  }
  vec3 emission = batch.emission.rgb;

  // The air and haze between the camera and the corner that the fragment shader does not lay: all of it, or with the
  // haze v3 near field laid per pixel, the lamp glow and the air past the froxel range. Additive particles hide nothing
  // behind them and so replace no in-scatter.
  const bool additive = (batch.kind.x & RASTER_HOST_PARTICLES_FLAG_ADDITIVE) != 0;
  vec3 inScatter = vec3(0.0f);
  vec3 transmittance = vec3(1.0f);
  vec3 glow = vec3(0.0f);
  if (hostArgs.media.x != 0.0f && distance > 0.0f)
  {
    vec3 scatter;
    if (rasterHostAirPerPixel())
    {
      scatter = rasterHostFarAir(position, transmittance);
      if (!additive)
      {
        glow = rasterHostHazeGlow(position);
      }
    }
    else
    {
      scatter = rasterParticleAir(position, hostArgs.cameraPosition.xyz, false, false, transmittance);
    }
    sky *= transmittance;
    emission *= transmittance;
    if (!additive)
    {
      inScatter = scatter * hostArgs.media.y;
    }
  }

  // The glow is stored pre-exposed, as the in-scatter is, so it fits a half.
  sky = clamp(sky, vec3(0.0f), vec3(65000.0f));
  inScatter = clamp(inScatter, vec3(0.0f), vec3(65000.0f));
  emission = clamp(emission, vec3(0.0f), vec3(65000.0f));
  glow = clamp(glow * hostArgs.media.y, vec3(0.0f), vec3(65000.0f));
  HostLight[threadIndex * 2] =
    uvec4(f32tof16(sky.r) | (f32tof16(sky.g) << 16), f32tof16(sky.b) | (f32tof16(inScatter.r) << 16),
          f32tof16(inScatter.g) | (f32tof16(inScatter.b) << 16), packHostTransmittance(transmittance));
  HostLight[threadIndex * 2 + 1] =
    uvec4(f32tof16(emission.r) | (f32tof16(emission.g) << 16), f32tof16(emission.b) | (f32tof16(glow.r) << 16),
          f32tof16(glow.g) | (f32tof16(glow.b) << 16), 0);
}
