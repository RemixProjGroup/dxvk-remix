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

// Writes one level of a min/max opacity chain (opacity_chain_shared.h): level 0 from the texture, and every other level
// from the level before it, which lies in the same buffer.

#include "opacity_chain_shared.h"

layout(push_constant)
ConstantBuffer<OpacityChainBuildArgs> cb;

// Bound with a sampler that clamps to the edge.
layout(binding = OPACITY_CHAIN_BINDING_TEXTURE_INPUT)
Sampler2D OpacityTexture;

layout(binding = OPACITY_CHAIN_BINDING_CHAIN)
RWStructuredBuffer<uint16_t> Chain;

uint cellFromTexels(uint2 cell)
{
  const float2 rcpTextureSize = 1.0f / float2(cb.textureWidth, cb.textureHeight);
  float lowest = 1.0f;
  float highest = 0.0f;
  for (uint i = 0; i < 4; i++)
  {
    // A gather at the corner that four texels share returns exactly these four.
    const float2 corner = float2((cell << OPACITY_CHAIN_CELL_SHIFT) + uint2(1 + (i & 1) * 2, 1 + (i >> 1) * 2));
    const float4 opacities = OpacityTexture.GatherAlpha(corner * rcpTextureSize);
    lowest = min(lowest, min(min(opacities.x, opacities.y), min(opacities.z, opacities.w)));
    highest = max(highest, max(max(opacities.x, opacities.y), max(opacities.z, opacities.w)));
  }
  return opacityChainPack(opacityChainEncodeLowest(lowest), opacityChainEncodeHighest(highest));
}

uint cellFromLevelBefore(uint2 cell)
{
  const uint level = cb.level - 1;
  const uint2 cells = uint2(opacityChainCells(cb.textureWidth, level), opacityChainCells(cb.textureHeight, level));
  const uint offset = opacityChainLevelOffset(cb.textureWidth, cb.textureHeight, level);
  uint merged = opacityChainPack(255, 0);
  for (uint i = 0; i < 4; i++)
  {
    // A level with an odd number of cells has no second child at its end.
    const uint2 child = min(cell * 2 + uint2(i & 1, i >> 1), cells - 1);
    merged = opacityChainMerge(merged, uint(Chain[offset + child.y * cells.x + child.x]));
  }
  return merged;
}

[shader("compute")]
[numthreads(OPACITY_CHAIN_THREADS_PER_EDGE, OPACITY_CHAIN_THREADS_PER_EDGE, 1)]
void main(uint2 cell : SV_DispatchThreadID)
{
  const uint2 cells = uint2(opacityChainCells(cb.textureWidth, cb.level), opacityChainCells(cb.textureHeight, cb.level));
  if (any(cell >= cells))
  {
    return;
  }

  const uint value = cb.level == 0 ? cellFromTexels(cell) : cellFromLevelBefore(cell);
  Chain[opacityChainLevelOffset(cb.textureWidth, cb.textureHeight, cb.level) + cell.y * cells.x + cell.x] = uint16_t(value);
}
