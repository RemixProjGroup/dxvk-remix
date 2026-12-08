/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#include "rtx/pass/image_utils/material_texture_prep.h"

layout(binding = MATERIAL_TEXTURE_PREP_SOURCE0)
Sampler2D Source0;

layout(binding = MATERIAL_TEXTURE_PREP_SOURCE1)
Sampler2D Source1;

layout(binding = MATERIAL_TEXTURE_PREP_PALETTE)
Sampler2D Palette;

layout(rgba8, binding = MATERIAL_TEXTURE_PREP_OUTPUT)
RWTexture2D<float4> Output;

layout(push_constant)
ConstantBuffer<MaterialTexturePrepArgs> cb;

float linearToGammaChannel(float c)
{
  return c <= 0.0031308f ? c * 12.92f : 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
}

float gammaToLinearChannel(float c)
{
  return c <= 0.04045f ? c / 12.92f : pow((c + 0.055f) / 1.055f, 2.4f);
}

// The stored RGB of a sample: an sRGB-format view returns linear values, which are encoded back.
float4 storedValues(float4 sampled, bool srgbFormat)
{
  if (srgbFormat)
  {
    sampled.r = linearToGammaChannel(saturate(sampled.r));
    sampled.g = linearToGammaChannel(saturate(sampled.g));
    sampled.b = linearToGammaChannel(saturate(sampled.b));
  }
  return sampled;
}

float prepLuminance(float3 rgb)
{
  return dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
}

float readChannel(float4 value, uint channel)
{
  switch (channel)
  {
  case 0: return value.r;
  case 1: return value.g;
  case 2: return value.b;
  case 3: return value.a;
  default: return prepLuminance(value.rgb);
  }
}

float channelValue(uint desc, float scale, float bias, float4 source0, float4 source1)
{
  const uint from = desc & MATERIAL_TEXTURE_PREP_FROM_MASK;
  if (from == MATERIAL_TEXTURE_PREP_FROM_ONE)
  {
    return 1.0f;
  }
  float value = readChannel(from == MATERIAL_TEXTURE_PREP_FROM_SOURCE0 ? source0 : source1,
                            (desc >> MATERIAL_TEXTURE_PREP_CHANNEL_SHIFT) & MATERIAL_TEXTURE_PREP_CHANNEL_MASK);
  if ((desc & MATERIAL_TEXTURE_PREP_LINEARIZE) != 0)
  {
    value = gammaToLinearChannel(saturate(value));
  }
  if ((desc & MATERIAL_TEXTURE_PREP_INVERT) != 0)
  {
    value = 1.0f - value;
  }
  return value * scale + bias;
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 idx : SV_DispatchThreadID)
{
  if (any(idx >= cb.extent))
  {
    return;
  }

  // Texel centers. The sources are read with nearest filtering, so a source of the output's size reads its own texels.
  const float2 uv = (float2(idx) + 0.5f) / float2(cb.extent);
  const float4 source0 = storedValues(Source0.SampleLevel(uv, cb.lod0), (cb.flags & MATERIAL_TEXTURE_PREP_SOURCE0_SRGB) != 0);
  const float4 source1 = storedValues(Source1.SampleLevel(uv, cb.lod1), (cb.flags & MATERIAL_TEXTURE_PREP_SOURCE1_SRGB) != 0);

  float4 result;
  result.r = channelValue(cb.channel0, cb.scale0, cb.bias0, source0, source1);
  result.g = channelValue(cb.channel1, cb.scale1, cb.bias1, source0, source1);
  result.b = channelValue(cb.channel2, cb.scale2, cb.bias2, source0, source1);
  result.a = channelValue(cb.channel3, cb.scale3, cb.bias3, source0, source1);

  if ((cb.flags & MATERIAL_TEXTURE_PREP_USE_PALETTE) != 0)
  {
    const float2 paletteUv = float2(saturate(prepLuminance(saturate(result.rgb))), saturate(cb.paletteRow));
    const float4 entry = storedValues(Palette.SampleLevel(paletteUv, 0.0f), (cb.flags & MATERIAL_TEXTURE_PREP_PALETTE_SRGB) != 0);
    result.rgb = entry.rgb;
  }

  if ((cb.flags & MATERIAL_TEXTURE_PREP_USE_FLOOR) != 0)
  {
    result.rgb = max(result.rgb * float3(cb.tintR, cb.tintG, cb.tintB), float3(cb.floorValue));
  }

  Output[idx] = saturate(result);
}
