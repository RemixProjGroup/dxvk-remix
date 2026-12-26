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

// Reduces each tile of the material probe atlas to the sum, minimum and maximum of RGBA over its covered texels, their
// count and their bounding box: 18 words per tile, as material_probe::Tile::read reads them.

#include "rtx/pass/material_probe/material_probe_binding_indices.h"

layout(push_constant)
ConstantBuffer<MaterialProbeReduceArgs> cb;

layout(binding = MATERIAL_PROBE_BINDING_ATLAS)
Texture2D<float4> Atlas;

layout(binding = MATERIAL_PROBE_BINDING_TILES)
RWStructuredBuffer<uint> Tiles;

groupshared float4 s_sum[MATERIAL_PROBE_REDUCE_THREADS];
groupshared float4 s_min[MATERIAL_PROBE_REDUCE_THREADS];
groupshared float4 s_max[MATERIAL_PROBE_REDUCE_THREADS];
groupshared uint s_count[MATERIAL_PROBE_REDUCE_THREADS];
groupshared uint4 s_box[MATERIAL_PROBE_REDUCE_THREADS];

[shader("compute")]
[numthreads(MATERIAL_PROBE_REDUCE_THREADS, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint threadIndex : SV_GroupIndex)
{
  const uint tile = groupId.x;
  const uint2 origin = uint2(tile % cb.tileColumns, tile / cb.tileColumns) * cb.tileSize;
  const uint texels = cb.tileSize.x * cb.tileSize.y;

  float4 sum = float4(0.f);
  float4 minimum = float4(65504.f);
  float4 maximum = float4(-65504.f);
  uint count = 0;
  uint4 box = uint4(0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u);
  for (uint i = threadIndex; i < texels; i += MATERIAL_PROBE_REDUCE_THREADS)
  {
    const uint2 local = uint2(i % cb.tileSize.x, i / cb.tileSize.x);
    const float4 texel = Atlas[origin + local];
    if (all(texel == float4(cb.sentinel)))
    {
      continue;
    }
    sum += texel;
    minimum = min(minimum, texel);
    maximum = max(maximum, texel);
    count++;
    box = uint4(min(box.xy, local), max(box.zw, local));
  }
  s_sum[threadIndex] = sum;
  s_min[threadIndex] = minimum;
  s_max[threadIndex] = maximum;
  s_count[threadIndex] = count;
  s_box[threadIndex] = box;
  GroupMemoryBarrierWithGroupSync();

  for (uint stride = MATERIAL_PROBE_REDUCE_THREADS / 2; stride > 0; stride >>= 1)
  {
    if (threadIndex < stride)
    {
      const uint other = threadIndex + stride;
      s_sum[threadIndex] += s_sum[other];
      s_min[threadIndex] = min(s_min[threadIndex], s_min[other]);
      s_max[threadIndex] = max(s_max[threadIndex], s_max[other]);
      s_count[threadIndex] += s_count[other];
      s_box[threadIndex] = uint4(min(s_box[threadIndex].xy, s_box[other].xy), max(s_box[threadIndex].zw, s_box[other].zw));
    }
    GroupMemoryBarrierWithGroupSync();
  }

  if (threadIndex == 0)
  {
    const uint base = tile * 18;
    const uint4 tileBox = s_count[0] != 0 ? s_box[0] : uint4(0u);
    [unroll]
    for (uint c = 0; c < 4; ++c)
    {
      Tiles[base + c] = asuint(s_sum[0][c]);
      Tiles[base + 4 + c] = asuint(s_min[0][c]);
      Tiles[base + 8 + c] = asuint(s_max[0][c]);
      Tiles[base + 13 + c] = tileBox[c];
    }
    Tiles[base + 12] = s_count[0];
    Tiles[base + 17] = 0;
  }
}
