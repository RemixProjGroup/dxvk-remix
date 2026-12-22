#pragma once

// The interface between the raster particle vertex and fragment shaders.

struct RasterParticleVertex
{
  float4 position : SV_Position;
  // Linear radiance, pre-exposed, and the alpha before the sprite's shape.
  float4 color : COLOR;
  // -1..1 across the billboard.
  float2 corner : TEXCOORD0;
  // Distance along the view axis, in world units.
  float viewDepth : TEXCOORD1;
  // Distance from the camera, in world units.
  float viewDistance : TEXCOORD4;
  // Facing and emitter flags.
  nointerpolation uint2 shape : TEXCOORD2;
  // 1 / soft fade distance, or 0 for a hard depth test.
  nointerpolation float softScale : TEXCOORD3;
};

vec4 rasterParticleProject(vec3 world)
{
  vec4 clip = mul(cb.camera.viewToProjection, mul(cb.camera.worldToView, vec4(world, 1.0f)));
  clip.y = -clip.y;
  return clip;
}
