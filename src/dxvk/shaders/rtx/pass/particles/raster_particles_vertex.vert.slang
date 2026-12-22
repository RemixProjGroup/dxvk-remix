// A raster particle's billboard: six vertices per pool entry, drawn at output resolution with the unjittered camera
// (documentation/RasterParticles.md, Drawing). Pool entries past their emitter's live count become degenerate.

#define RASTER_PARTICLES_DRAW
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_draw.h"

[shader("vertex")]
RasterParticleVertex main(uint vertexIndex : SV_VertexID)
{
  RasterParticleVertex output;
  output.position = vec4(0.0f, 0.0f, -1.0f, 1.0f);
  output.color = vec4(0.0f);
  output.corner = vec2(0.0f);
  output.viewDepth = 0.0f;
  output.viewDistance = 0.0f;
  output.shape = uvec2(0, 0);
  output.softScale = 0.0f;

  const uint index = vertexIndex / 6;
  const uint e = findEmitterByOffset(index);
  const RasterParticleEmitterGpu emitter = particleArgs.emitters[e];
  if (index < emitter.slice.x || index - emitter.slice.x >= min(ParticleCounts[emitter.misc.y], emitter.slice.y))
  {
    return output;
  }
  // Rain and snow are not seen from inside a medium (under water).
  if ((emitter.kind.z & RASTER_PARTICLES_FLAG_PRECIPITATION) != 0 && particleArgs.media.z != 0.0f)
  {
    return output;
  }

  const RasterParticle p = Particles[index];
  const float t = saturate(p.positionAge.w / max(p.velocityLifetime.w, 1.0e-6f));
  const float size = lerp(emitter.size.x, emitter.size.y, t) * p.data.x;
  const vec4 c = lerp(emitter.colorStart, emitter.colorEnd, t);
  const vec3 radiance = c.rgb * unpackParticleLight(p.light) + emitter.emission.rgb;
  float alpha = c.a;

  const vec2 corners[6] = { vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1) };
  const vec2 q = corners[vertexIndex % 6];

  vec3 centre = p.positionAge.xyz;
  vec3 right = vec3(0.0f);
  vec3 up = vec3(0.0f);
  uint facing = emitter.kind.y;
  if (facing == RASTER_PARTICLES_FACING_VELOCITY)
  {
    const vec3 v = p.velocityLifetime.xyz;
    const vec3 toCamera = particleArgs.cameraPosition.xyz - centre;
    const float speed = length(v);
    const vec3 side = cross(v, toCamera);
    if (speed > 1.0e-6f && length(side) > 1.0e-3f * speed * length(toCamera))
    {
      const vec3 direction = v / speed;
      const float trail = speed * emitter.motion.w;
      centre -= direction * (trail * 0.5f);
      right = normalize(side) * (size * 0.5f);
      up = direction * ((size + trail) * 0.5f);
    }
    else
    {
      facing = RASTER_PARTICLES_FACING_CAMERA;
    }
  }
  if (facing == RASTER_PARTICLES_FACING_CAMERA)
  {
    right = particleArgs.cameraRight.xyz * (size * 0.5f);
    up = particleArgs.cameraUp.xyz * (size * 0.5f);
  }
  else if (facing == RASTER_PARTICLES_FACING_HORIZONTAL)
  {
    const vec3 n = particleArgs.worldUp.xyz;
    const vec3 a = abs(n.z) < 0.999f ? normalize(cross(n, vec3(0.0f, 0.0f, 1.0f))) : vec3(1.0f, 0.0f, 0.0f);
    right = a * (size * 0.5f);
    up = cross(n, a) * (size * 0.5f);
  }

  // A particle is at least the minimum width across. Thinner ones widen and fade in proportion,
  // so distant ones keep their coverage instead of flickering between pixels.
  const vec4 middle = rasterParticleProject(centre);
  const vec4 sideEdge = rasterParticleProject(centre + right);
  if (middle.w > 0.0f && sideEdge.w > 0.0f)
  {
    const vec2 viewport = vec2(particleArgs.resolution.xy) * 0.5f;
    const float halfWidth = length((sideEdge.xy / sideEdge.w - middle.xy / middle.w) * viewport);
    const float minHalfWidth = particleArgs.time.z * 0.5f;
    if (halfWidth > 0.0f && halfWidth < minHalfWidth)
    {
      const float widen = minHalfWidth / halfWidth;
      right *= widen;
      alpha /= widen;
      if (facing != RASTER_PARTICLES_FACING_VELOCITY)
      {
        up *= widen;
        alpha /= widen;
      }
    }
  }

  const vec3 world = centre + right * q.x + up * q.y;
  output.position = rasterParticleProject(world);
  output.viewDepth = abs(mul(cb.camera.worldToView, vec4(world, 1.0f)).z);
  output.viewDistance = length(world - particleArgs.cameraPosition.xyz);
  output.color = vec4(radiance, alpha);
  output.corner = q;
  output.shape = uvec2(facing, emitter.kind.z);
  output.softScale = emitter.size.w > 0.0f ? 1.0f / emitter.size.w : 0.0f;
  return output;
}
