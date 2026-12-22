// Appends this frame's new raster particles to their emitters' slices (documentation/RasterParticles.md, Spawning and
// Shelter). One thread per spawn. Past a slice's capacity a spawn is dropped.

#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_light.slangh"
#include "rtx/pass/particles/raster_particles_shelter.slangh"

vec3 randomDirection(inout uint state)
{
  const float z = rasterParticleRandom(state) * 2.0f - 1.0f;
  const float phi = rasterParticleRandom(state) * 6.28318531f;
  const float r = sqrt(max(0.0f, 1.0f - z * z));
  return vec3(r * cos(phi), r * sin(phi), z);
}

// Returns a direction uniform in the cone of the given cosine around the axis.
vec3 coneDirection(vec3 axis, float cosCone, inout uint state)
{
  const float z = lerp(1.0f, cosCone, rasterParticleRandom(state));
  const float phi = rasterParticleRandom(state) * 6.28318531f;
  const float r = sqrt(max(0.0f, 1.0f - z * z));
  const vec3 t = abs(axis.z) < 0.999f ? normalize(cross(axis, vec3(0.0f, 0.0f, 1.0f))) : vec3(1.0f, 0.0f, 0.0f);
  const vec3 b = cross(axis, t);
  return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + axis * z);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint threadIndex : SV_DispatchThreadID)
{
  if (particleArgs.counts.x == 0 || threadIndex >= particleArgs.counts.w)
  {
    return;
  }

  const uint e = findEmitterBySpawn(threadIndex);
  const RasterParticleEmitterGpu emitter = particleArgs.emitters[e];
  if (threadIndex < emitter.slice.z || threadIndex >= emitter.slice.z + emitter.slice.w)
  {
    return;
  }

  const uint k = threadIndex - emitter.slice.z;
  const uint seed = rasterParticleHash(emitter.misc.x ^ rasterParticleHash(particleArgs.counts.y * 4099u + emitter.misc.y) ^ rasterParticleHash(k * 2654435761u));
  uint state = seed;

  vec3 local = vec3(0.0f);
  if (emitter.kind.x == RASTER_PARTICLES_SHAPE_BOX || emitter.kind.x == RASTER_PARTICLES_SHAPE_CAMERA_VOLUME)
  {
    local = (vec3(rasterParticleRandom(state), rasterParticleRandom(state), rasterParticleRandom(state)) * 2.0f - 1.0f) * emitter.extent.xyz;
  }
  else if (emitter.kind.x == RASTER_PARTICLES_SHAPE_SPHERE)
  {
    local = randomDirection(state) * (emitter.extent.x * pow(rasterParticleRandom(state), 1.0f / 3.0f));
  }

  vec3 position;
  if (emitter.kind.x == RASTER_PARTICLES_SHAPE_CAMERA_VOLUME)
  {
    position = cameraVolumeCentre(emitter) + emitterLocalToWorldDirection(emitter, local);
  }
  else
  {
    position = vec3(dot(emitter.transform[0], vec4(local, 1.0f)), dot(emitter.transform[1], vec4(local, 1.0f)), dot(emitter.transform[2], vec4(local, 1.0f)));
  }

  vec3 velocity = emitter.velocity.xyz;
  if (emitter.velocity.w > 0.0f)
  {
    velocity += coneDirection(emitter.axis.xyz, emitter.axis.w, state) * emitter.velocity.w;
  }
  const float lifetime = lerp(emitter.motion.x, emitter.motion.y, rasterParticleRandom(state));

  // A spawn under cover is dropped. A free one dies where its straight path meets the scene.
  // topLevelAS is this frame's opaque TLAS (the pass runs after path tracing).
  float travel = 3.0e38f;
  const float speed = length(velocity);
  if ((emitter.kind.z & RASTER_PARTICLES_FLAG_SHELTER) != 0 && particleArgs.cameraPosition.w != 0.0f && speed > 1.0e-6f)
  {
    const vec3 direction = velocity / speed;
    if (traceShelterRay(position, -direction, 1000.0f * particleArgs.worldUp.w, true) >= 0.0f)
    {
      InterlockedAdd(TargetCounts[RASTER_PARTICLES_COUNTER_SHELTERED], 1);
      return;
    }
    const float hit = traceShelterRay(position, direction, speed * lifetime, false);
    if (hit >= 0.0f)
    {
      travel = hit;
      InterlockedAdd(TargetCounts[RASTER_PARTICLES_COUNTER_LANDED], 1);
    }
  }

  RasterParticle p;
  // A prewarmed spawn starts at a random point of its life, so a new volume is not filled by one generation.
  const float age = emitter.state.y > 0.0f ? rasterParticleRandom(state) * min(emitter.state.y, lifetime) : 0.0f;
  p.positionAge = vec4(position, age);
  p.velocityLifetime = vec4(velocity, lifetime);
  p.data = vec4(1.0f - emitter.size.z * rasterParticleRandom(state), travel, float(rasterParticleHash(seed) & 0xffffffu), 0.0f);
  // A drop that comes in through a hole in a roof can start inside the room, so every direction is traced here.
  float skyShare = 1.0f;
  if (takesSkyLight(emitter))
  {
    const uint directions = skyDirectionCount(emitter);
    skyShare = 0.0f;
    for (uint i = 0; i < directions; ++i)
    {
      skyShare += traceSkyShare(emitter, position, i) / float(directions);
    }
  }
  p.light = packParticleLight(rasterParticleLight(emitter, position, skyShare), skyShare);

  uint slot;
  InterlockedAdd(TargetCounts[emitter.misc.y], 1, slot);
  if (slot < emitter.slice.y)
  {
    TargetParticles[emitter.slice.x + slot] = p;
  }
  else
  {
    InterlockedAdd(TargetCounts[RASTER_PARTICLES_COUNTER_DROPPED], 1);
  }
}
