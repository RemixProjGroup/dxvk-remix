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
#include "glow_mask.h"

layout(binding = GLOW_MASK_INPUT)
Sampler2D<float4> Source;

layout(rgba16f, binding = GLOW_MASK_OUTPUT)
RWTexture2D<float4> Glow;

layout(push_constant)
ConstantBuffer<GlowMaskArgs> cb;

// The brightest texel of the source's peak mip, which every thread of a group measures together. A mip of a few dozen
// texels per side averages out single hot texels.
groupshared float s_peak[256];

float measurePeak(uint threadIndex) {
  float peak = 0.0;
  const uint count = cb.peakExtent.x * cb.peakExtent.y;
  for (uint i = threadIndex; i < count; i += 256) {
    const uint2 texel = uint2(i % cb.peakExtent.x, i / cb.peakExtent.x);
    const float2 uv = (float2(texel) + 0.5) / float2(cb.peakExtent);
    const float3 color = Source.SampleLevel(uv, float(cb.peakLevel)).rgb;
    peak = max(peak, max(color.r, max(color.g, color.b)));
  }
  s_peak[threadIndex] = peak;
  GroupMemoryBarrierWithGroupSync();
  for (uint stride = 128; stride > 0; stride >>= 1) {
    if (threadIndex < stride) {
      s_peak[threadIndex] = max(s_peak[threadIndex], s_peak[threadIndex + stride]);
    }
    GroupMemoryBarrierWithGroupSync();
  }
  return s_peak[0];
}

// Keeps the color of a texel whose brightest channel is above the threshold, so the lit parts of a light-source
// texture glow and its dark parts, such as a torch's stick or a lamp's frame, do not. Normalized, each texture's
// brightest part glows equally strongly, however bright the texture is drawn.
[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 idx : SV_DispatchThreadID, uint threadIndex : SV_GroupIndex) {
  float peak = 1.0;
  if (cb.normalize) {
    peak = max(measurePeak(threadIndex), 0.05);
  }
  if (any(idx >= cb.extent)) {
    return;
  }

  const float2 uv = (float2(idx) + 0.5) / float2(cb.extent);
  const float3 color = Source.SampleLevel(uv, 0).rgb / peak;
  const float brightness = max(color.r, max(color.g, color.b));
  float mask = smoothstep(cb.threshold, cb.threshold + max(cb.softness, 1e-4), brightness);
  if (cb.exponent > 0.0) {
    mask *= pow(saturate(brightness), cb.exponent);
  }
  const float warmHue = smoothstep(0.05, 0.35, (color.r - color.b) / max(brightness, 1e-4));
  mask *= lerp(1.0, warmHue, saturate(cb.warmth));
  Glow[idx] = float4(color * mask, 1.0);
}
