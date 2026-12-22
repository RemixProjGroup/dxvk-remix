// Ages, moves and relights last frame's raster particles, and compacts the survivors into this frame's pool, slice by
// slice (documentation/RasterParticles.md, Simulation). One thread per pool entry in use.

#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_light.slangh"
#include "rtx/pass/particles/raster_particles_shelter.slangh"

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint threadIndex : SV_DispatchThreadID)
{
  if (particleArgs.counts.x == 0 || threadIndex >= particleArgs.counts.z)
  {
    return;
  }

  const uint e = findEmitterByOffset(threadIndex);
  const RasterParticleEmitterGpu emitter = particleArgs.emitters[e];
  if (threadIndex < emitter.slice.x || emitter.state.x != 0.0f)
  {
    return;
  }

  const uint local = threadIndex - emitter.slice.x;
  const uint count = min(SourceCounts[emitter.misc.y], emitter.slice.y);
  if (local >= count)
  {
    return;
  }

  RasterParticle p = SourceParticles[emitter.slice.x + local];
  const float dt = particleArgs.time.x;
  p.positionAge.w += dt;
  if (p.positionAge.w >= p.velocityLifetime.w)
  {
    return;
  }

  // Turbulence is a slow sway with a phase of its own per particle.
  const uint seed = uint(p.data.z);
  const vec3 phase = vec3(float(rasterParticleHash(seed)), float(rasterParticleHash(seed + 1)), float(rasterParticleHash(seed + 2))) * (6.28318531f / 4294967296.0f);
  const vec3 sway = sin(vec3(1.3f, 1.7f, 1.1f) * particleArgs.time.y + phase);
  vec3 velocity = p.velocityLifetime.xyz * exp(-emitter.acceleration.w * dt);
  velocity += (emitter.acceleration.xyz + sway * emitter.motion.z) * dt;
  const vec3 step = velocity * dt;
  p.positionAge.xyz += step;
  p.data.y -= length(step);
  if (p.data.y <= 0.0f)
  {
    return;
  }
  if (emitter.kind.x == RASTER_PARTICLES_SHAPE_CAMERA_VOLUME && !insideCameraVolume(emitter, p.positionAge.xyz))
  {
    return;
  }

  p.velocityLifetime.xyz = velocity;
  // One ray per frame, over the directions in turn, blended over about one round of them.
  float skyShare = 1.0f;
  if (takesSkyLight(emitter))
  {
    const uint directions = skyDirectionCount(emitter);
    const float open = traceSkyShare(emitter, p.positionAge.xyz, (seed + particleArgs.counts.y) % directions);
    skyShare = lerp(unpackParticleSkyShare(p.light), open, 1.0f / float(directions));
  }
  p.light = packParticleLight(rasterParticleLight(emitter, p.positionAge.xyz, skyShare), skyShare);

  uint slot;
  InterlockedAdd(TargetCounts[emitter.misc.y], 1, slot);
  if (slot < emitter.slice.y)
  {
    TargetParticles[emitter.slice.x + slot] = p;
  }
}
