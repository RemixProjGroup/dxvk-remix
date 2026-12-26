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
#include "emission_product.h"

layout(binding = EMISSION_PRODUCT_MAP)
Sampler2D<float4> EmissionMap;

layout(binding = EMISSION_PRODUCT_COLOUR)
Sampler2D<float4> Colour;

layout(rgba8, binding = EMISSION_PRODUCT_OUTPUT)
RWTexture2D<float4> Product;

layout(push_constant)
ConstantBuffer<EmissionProductArgs> cb;

float3 encoded(float3 value, uint isLinear) {
  return isLinear ? pow(max(value, 0.0), 1.0 / 2.2) : value;
}

// Writes an emission map times a colour texture and a tint. The product of gamma encoded values is their encoded product.
[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 idx : SV_DispatchThreadID) {
  if (any(idx >= cb.extent)) {
    return;
  }

  const float2 uv = (float2(idx) + 0.5) / float2(cb.extent);
  const float3 emission = cb.hasMap ? encoded(EmissionMap.SampleLevel(uv, cb.mapLevel).rgb, cb.mapIsLinear) : float3(1.0);
  const float3 colour = encoded(Colour.SampleLevel(uv, cb.colourLevel).rgb, cb.colourIsLinear);
  Product[idx] = float4(emission * colour * cb.tint, 1.0);
}
