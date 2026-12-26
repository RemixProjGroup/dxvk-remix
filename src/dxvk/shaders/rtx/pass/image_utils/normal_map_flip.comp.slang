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
#include "normal_map_flip.h"

layout(binding = NORMAL_MAP_FLIP_INPUT)
Sampler2D<float4> Source;

layout(rgba8, binding = NORMAL_MAP_FLIP_OUTPUT)
RWTexture2D<float4> Flipped;

layout(push_constant)
ConstantBuffer<NormalMapFlipArgs> cb;

// Copies one mip level of a tangent-space normal map with X in red and Y in green, and turns the marked axes over. The
// channels hold -1 to 1 as 0 to 1, so turning an axis over is one minus its value.
[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 idx : SV_DispatchThreadID) {
  if (any(idx >= cb.extent)) {
    return;
  }

  const float2 normal = Source.Load(int3(idx, cb.level)).rg;
  Flipped[idx] = float4((cb.flips & 1) != 0 ? 1.0 - normal.x : normal.x,
                        (cb.flips & 2) != 0 ? 1.0 - normal.y : normal.y, 0.0, 1.0);
}
