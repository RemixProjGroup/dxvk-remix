#pragma once

// The interface between the host particle vertex and fragment shaders (documentation/RasterParticles.md, Host particle
// batches).

struct RasterHostParticleVertexOutput
{
  float4 position : SV_Position;
  // The vertex colour (0xAARRGGBB unpacked), which multiplies the texture.
  float4 color : COLOR;
  float2 texcoord : TEXCOORD0;
  // Lit radiance times the transmittance to the camera, pre-exposed.
  float3 light : TEXCOORD1;
  // The air's in-scatter in front of the corner, pre-exposed.
  float3 inScatter : TEXCOORD2;
  // x: distance along the view axis, y: distance from the camera, both in world units.
  float2 distances : TEXCOORD3;
};
