// Makes the triangles of one of the game's own particle draws for the raster particle pass
// (documentation/RasterParticles.md, Particles a game draws). It reads the draw's vertex and index buffers as the runtime
// holds them, a triangle list, strip or fan, and writes three corners per triangle in the host particle vertex layout, in
// world space with their texture transform applied. One thread per corner.

#include "rtx/pass/particles/raster_particles_common.h"

layout(binding = RASTER_PARTICLES_BINDING_GATHER_POSITIONS)
StructuredBuffer<uint> Positions;

layout(binding = RASTER_PARTICLES_BINDING_GATHER_TEXCOORDS)
StructuredBuffer<uint> Texcoords;

layout(binding = RASTER_PARTICLES_BINDING_GATHER_COLORS)
StructuredBuffer<uint> Colors;

layout(binding = RASTER_PARTICLES_BINDING_GATHER_INDICES)
StructuredBuffer<uint> Indices;

layout(binding = RASTER_PARTICLES_BINDING_GATHER_OUTPUT)
RWStructuredBuffer<RasterHostParticleVertex> Corners;

layout(push_constant)
ConstantBuffer<RasterTaggedParticleGatherArgs> gather;

bool isFinite3(vec3 v)
{
  return !any(isnan(v)) && !any(isinf(v));
}

// Returns the vertex at a place of the draw's index list, or that place itself when the draw has no indices.
uint loadIndex(uint place)
{
  if ((gather.flags & RASTER_TAGGED_PARTICLES_INDEX16) != 0)
  {
    const uint index = gather.indexOffset + place;
    return (Indices[index >> 1] >> ((index & 1) * 16)) & 0xffff;
  }
  if ((gather.flags & RASTER_TAGGED_PARTICLES_INDEX32) != 0)
  {
    return Indices[gather.indexOffset + place];
  }
  return place;
}

vec3 loadPosition(uint vertex)
{
  const uint offset = gather.positionOffset + vertex * gather.positionStride;
  const vec4 position = vec4(asfloat(Positions[offset]), asfloat(Positions[offset + 1]), asfloat(Positions[offset + 2]), 1.0f);
  return vec3(dot(gather.objectToWorld[0], position), dot(gather.objectToWorld[1], position), dot(gather.objectToWorld[2], position));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint threadIndex : SV_DispatchThreadID)
{
  if (threadIndex >= gather.outputCount)
  {
    return;
  }

  // An empty triangle: its corners are one point.
  RasterHostParticleVertex result;
  result.position = vec4(0.0f, 0.0f, 0.0f, 0.0f);
  result.texcoord = vec2(0.0f, 0.0f);
  result.color = 0;
  result.batch = gather.batch;

  if (threadIndex < gather.cornerCount)
  {
    const uint triangle = threadIndex / 3;
    const uint corner = threadIndex % 3;
    uint3 places = uint3(triangle * 3, triangle * 3 + 1, triangle * 3 + 2);
    if ((gather.flags & RASTER_TAGGED_PARTICLES_STRIP) != 0)
    {
      places = uint3(triangle, triangle + 1, triangle + 2);
    }
    else if ((gather.flags & RASTER_TAGGED_PARTICLES_FAN) != 0)
    {
      places = uint3(0, triangle + 1, triangle + 2);
    }

    const uint3 vertices = uint3(loadIndex(places.x), loadIndex(places.y), loadIndex(places.z));
    if (all(vertices < uint3(gather.vertexCount)))
    {
      const vec3 positions[3] = { loadPosition(vertices.x), loadPosition(vertices.y), loadPosition(vertices.z) };
      if (isFinite3(positions[0]) && isFinite3(positions[1]) && isFinite3(positions[2]))
      {
        const uint vertex = vertices[corner];
        const uint offset = gather.texcoordOffset + vertex * gather.texcoordStride;
        vec4 texcoord = vec4(0.0f, 0.0f, 1.0f, 1.0f);
        if ((gather.flags & RASTER_TAGGED_PARTICLES_HALF_TEXCOORD) != 0)
        {
          texcoord.xy = vec2(f16tof32(Texcoords[offset] & 0xffff), f16tof32(Texcoords[offset] >> 16));
        }
        else
        {
          texcoord.xy = vec2(asfloat(Texcoords[offset]), asfloat(Texcoords[offset + 1]));
        }
        const vec2 transformed = vec2(dot(gather.textureTransform[0], texcoord), dot(gather.textureTransform[1], texcoord));

        result.position = vec4(positions[corner], 0.0f);
        result.texcoord = any(isnan(transformed)) || any(isinf(transformed)) ? vec2(0.0f, 0.0f) : transformed;
        result.color = (gather.flags & RASTER_TAGGED_PARTICLES_COLOR) != 0
          ? Colors[gather.colorOffset + vertex * gather.colorStride]
          : 0xffffffffu;
      }
    }
  }

  Corners[threadIndex] = result;
}
