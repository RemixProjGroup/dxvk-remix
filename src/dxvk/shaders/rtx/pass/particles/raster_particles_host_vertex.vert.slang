// A host particle quad: six vertices per quad from its four corners, drawn at output resolution with the unjittered
// camera (documentation/RasterParticles.md, Host particle batches). One draw per batch.
// The tagged variant draws the triangles raster_particles_tagged_gather.comp.slang made of a game's own particle draw.

//!variant raster_particles_host_vertex.vert
//!>       RASTER_PARTICLES_TAGGED=0

//!variant raster_particles_tagged_vertex.vert
//!>       RASTER_PARTICLES_TAGGED=1

//!end-variants

#define RASTER_PARTICLES_DRAW
#define RASTER_PARTICLES_HOST
#include "rtx/pass/particles/raster_particles_bindings.slangh"
#include "rtx/pass/particles/raster_particles_draw.h"
#include "rtx/pass/particles/raster_particles_host_draw.h"

[shader("vertex")]
RasterHostParticleVertexOutput main(uint vertexIndex : SV_VertexID)
{
#if RASTER_PARTICLES_TAGGED
  const uint index = hostDraw.firstVertex + vertexIndex;
#else
  // The two triangles (0, 1, 2) and (0, 2, 3) of remixapi_ParticleBatchInfo.
  const uint corners[6] = { 0, 1, 2, 0, 2, 3 };
  const uint index = hostDraw.firstVertex + (vertexIndex / 6) * 4 + corners[vertexIndex % 6];
#endif

  const RasterHostParticleVertex v = HostVertices[index];
  const uvec4 light = HostLight[index * 2];
  const uvec4 glow = HostLight[index * 2 + 1];
  const vec3 world = v.position.xyz;

  RasterHostParticleVertexOutput output;
  output.position = rasterParticleProject(world);
  output.color = vec4(float((v.color >> 16) & 0xff), float((v.color >> 8) & 0xff), float(v.color & 0xff),
                      float(v.color >> 24)) * (1.0f / 255.0f);
  output.texcoord = v.texcoord;
  output.sky = vec3(f16tof32(light.x & 0xffff), f16tof32(light.x >> 16), f16tof32(light.y & 0xffff));
  output.emission = vec3(f16tof32(glow.x & 0xffff), f16tof32(glow.x >> 16), f16tof32(glow.y & 0xffff));
  output.inScatter = vec3(f16tof32(light.y >> 16), f16tof32(light.z & 0xffff), f16tof32(light.z >> 16));
  output.world = world;
  output.transmittance = unpackHostTransmittance(light.w);
  output.glow = vec3(f16tof32(glow.y >> 16), f16tof32(glow.z & 0xffff), f16tof32(glow.z >> 16));
  output.distances = vec2(abs(mul(cb.camera.worldToView, vec4(world, 1.0f)).z), length(world - hostArgs.cameraPosition.xyz));
  return output;
}
