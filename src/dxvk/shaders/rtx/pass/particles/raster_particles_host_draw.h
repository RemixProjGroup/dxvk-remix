#pragma once

// The interface between the host particle vertex and fragment shaders (documentation/RasterParticles.md, Host particle
// batches).

struct RasterHostParticleVertexOutput
{
  float4 position : SV_Position;
  // The vertex colour (0xAARRGGBB unpacked), which multiplies the texture.
  float4 color : COLOR;
  float2 texcoord : TEXCOORD0;
  // The sky's light times the transmittance of the air the corner carries, pre-exposed. The fragment shader scales it
  // by the sky's visibility at its pixel.
  float3 sky : TEXCOORD1;
  // The in-scatter of the air the corner carries, pre-exposed.
  float3 inScatter : TEXCOORD2;
  // x: distance along the view axis, y: distance from the camera, both in world units.
  float2 distances : TEXCOORD3;
  // The world position, where the fragment shader reads the froxel radiance and the haze.
  float3 world : TEXCOORD4;
  // The transmittance to the camera of the air the corner carries, which scales the froxel radiance.
  float3 transmittance : TEXCOORD5;
  // The haze v3 lamp glow in front of the corner, pre-exposed, when the fragment shader lays the haze.
  float3 glow : TEXCOORD6;
  // The emission times the transmittance of the air the corner carries, pre-exposed.
  float3 emission : TEXCOORD7;
};
