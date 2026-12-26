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
#include "rtx/utility/shader_types.h"
#include "rtx/utility/packing.slangh"
#include "water_ripples.h"

layout(binding = WATER_RIPPLES_INPUT)
Sampler2D<float4> Source;

layout(rgba8, binding = WATER_RIPPLES_OUTPUT)
RWTexture2D<float4> Ripples;

layout(push_constant)
ConstantBuffer<WaterRipplesArgs> cb;

// Writes one mip level of a water surface's ripples in the encoding a translucent material reads, from a tangent-space
// normal map whose channels hold -1 to 1 as 0 to 1. Matches encodeOctahedral in rtx_water_normals.cpp.
[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint2 idx : SV_DispatchThreadID) {
  if (any(idx >= cb.extent)) {
    return;
  }

  float3 sum = 0.0;
  for (uint y = 0; y < cb.footprint; ++y) {
    for (uint x = 0; x < cb.footprint; ++x) {
      const uint2 texel = min(idx * cb.footprint + uint2(x, y), cb.sourceExtent - 1);
      const float3 normal = Source.Load(int3(texel, 0)).rgb * 2.0 - 1.0;
      sum += normal / max(length(normal), 1e-4);
    }
  }

  // Texels without a direction leave the surface flat.
  const float3 mean = length(sum) > 1e-3 ? normalize(sum) : float3(0.0, 0.0, 1.0);
  const float3 ripple = normalize(float3(mean.xy * cb.strength, max(mean.z, 1e-4)));
  Ripples[idx] = float4(hemisphereDirectionToUnsignedOctahedral(ripple), 0.0, 1.0);
}
