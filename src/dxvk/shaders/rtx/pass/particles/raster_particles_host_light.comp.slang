// Lights the corners of this frame's host particle quads, as the path tracer lights a particle it resolves with the
// opacity lighting approximation (documentation/RasterParticles.md, Host particle batches). One thread per corner.

#define RASTER_PARTICLES_HOST
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_light.slangh"

uvec4 packHostLight(vec3 lit, vec3 inScatter)
{
  lit = clamp(lit, vec3(0.0f), vec3(65000.0f));
  inScatter = clamp(inScatter, vec3(0.0f), vec3(65000.0f));
  return uvec4(f32tof16(lit.r) | (f32tof16(lit.g) << 16), f32tof16(lit.b) | (f32tof16(inScatter.r) << 16),
               f32tof16(inScatter.g) | (f32tof16(inScatter.b) << 16), 0);
}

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

  vec3 lit = vec3(0.0f);
  if ((batch.kind.x & RASTER_HOST_PARTICLES_FLAG_UNLIT) == 0)
  {
    // The froxel radiance cache as the surface consumers read it, facing the camera, as a traced particle takes it.
    if (hostArgs.cameraPosition.w != 0.0f)
    {
      MinimalSurfaceInteraction surfaceInteraction;
      surfaceInteraction.position = position;
      lit += max(vec3(0.0f), evalVolumetricConsumerNEE(FilteredAccumulatedRadianceY, FilteredAccumulatedRadianceCoCg,
                                                       cb.volumeArgs, surfaceInteraction, -viewDirection, froxelVolumeMain));
    }

    // The sky provider's light: the view direction lifted a little above the horizon and the zenith, averaged.
    if (batch.emission.w > 0.0f && hostArgs.media.z != 0.0f)
    {
      vec3 view = worldToAtmosphereYUp(viewDirection, skyArgs.isZUp != 0u, skyArgs.flipUpAxis != 0u);
      view = normalize(view + vec3(0.0f, max(0.05f - view.y, 0.0f), 0.0f));
      const vec3 sky =
        sampleSkyAmbientForVolume(view, skyArgs, AtmosphereSkyViewLut, AtmosphereCloudSkyTransmittanceLut, AtmosphereSkyViewSampler) +
        sampleSkyAmbientForVolume(vec3(0.0f, 1.0f, 0.0f), skyArgs, AtmosphereSkyViewLut, AtmosphereCloudSkyTransmittanceLut,
                                  AtmosphereSkyViewSampler);
      lit += sky * (0.5f * hostArgs.media.y * batch.emission.w);
    }
  }
  lit += batch.emission.rgb;

  // The air and fog between the camera and the corner, as the composite gives a blended surface at that distance.
  // Additive particles hide nothing behind them and so replace no in-scatter.
  vec3 inScatter = vec3(0.0f);
  if (hostArgs.media.x != 0.0f && distance > 0.0f)
  {
    vec3 transmittance;
    const vec3 scatter = numosAerialPerspectiveAlongRay(skyArgs, viewDirection, distance, SkyApFarScatter,
                                                        SkyApFarTransmittance, SkyApSampler, transmittance);
    lit *= transmittance;
    if ((batch.kind.x & RASTER_HOST_PARTICLES_FLAG_ADDITIVE) == 0)
    {
      inScatter = scatter * hostArgs.media.y;
    }
  }

  HostLight[threadIndex] = packHostLight(lit, inScatter);
}
