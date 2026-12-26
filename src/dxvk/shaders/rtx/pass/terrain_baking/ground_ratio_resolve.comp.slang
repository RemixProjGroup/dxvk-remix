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
// Resolves one scratch tile of a ground draw into its cascade: the ratio (plain - black) / (white - black) of the three
// passes, blended into the cascade with the draw's own blend state, where the draw's own depth test passes against the
// cascade's height map. Same rules as ground_ratio::resolveTexel and ground_ratio::resolveDepth.

#include "rtx/pass/terrain_baking/ground_ratio_binding_indices.h"

layout(push_constant)
ConstantBuffer<GroundRatioArgs> cb;

layout(binding = GROUND_RATIO_BINDING_PLAIN)
Texture2D<float4> Plain;

layout(binding = GROUND_RATIO_BINDING_WHITE)
Texture2D<float4> White;

layout(binding = GROUND_RATIO_BINDING_BLACK)
Texture2D<float4> Black;

layout(binding = GROUND_RATIO_BINDING_CASCADE)
RWTexture2D<float4> Cascade;

// The plain pass's depth in the scratch tile.
layout(binding = GROUND_RATIO_BINDING_DEPTH)
Texture2D<float> Depth;

// One height key per cascade texel: smaller is higher, 1 where nothing wrote depth.
layout(binding = GROUND_RATIO_BINDING_HEIGHT)
RWTexture2D<float> Height;

bool depthPasses(float fragment, float stored)
{
  if (cb.depthTest == 0)
  {
    return true;
  }
  const float t = cb.depthTolerance;
  switch (cb.depthOp)
  {
  case 0: return false;
  case 1: return fragment < stored - t;
  case 2: return abs(fragment - stored) <= t;
  case 3: return fragment <= stored + t;
  case 4: return fragment > stored + t;
  case 5: return abs(fragment - stored) > t;
  case 6: return fragment >= stored - t;
  default: return true;
  }
}

float blendFactor(uint f, float srcC, float srcA, float dstC, float dstA)
{
  switch (f)
  {
  case GROUND_RATIO_FACTOR_ONE: return 1.f;
  case GROUND_RATIO_FACTOR_SRC_COLOR: return srcC;
  case GROUND_RATIO_FACTOR_INV_SRC_COLOR: return 1.f - srcC;
  case GROUND_RATIO_FACTOR_SRC_ALPHA: return srcA;
  case GROUND_RATIO_FACTOR_INV_SRC_ALPHA: return 1.f - srcA;
  case GROUND_RATIO_FACTOR_DST_COLOR: return dstC;
  case GROUND_RATIO_FACTOR_INV_DST_COLOR: return 1.f - dstC;
  case GROUND_RATIO_FACTOR_DST_ALPHA: return dstA;
  case GROUND_RATIO_FACTOR_INV_DST_ALPHA: return 1.f - dstA;
  default: return 0.f;
  }
}

// A linear draw's colour goes into the cascade gamma-encoded, as the renderer decodes it.
float3 encode(float3 linear)
{
  return cb.srgb != 0 ? pow(saturate(linear), 1.f / GROUND_RATIO_GAMMA) : linear;
}

[shader("compute")]
[numthreads(GROUND_RATIO_THREADS, GROUND_RATIO_THREADS, 1)]
void main(uint2 threadId : SV_DispatchThreadID)
{
  if (any(threadId >= cb.extent))
  {
    return;
  }
  const int2 scratch = cb.scratchOrigin + int2(threadId);
  const float4 plain = Plain[scratch];
  if (all(plain == float4(cb.sentinel)))
  {
    return;
  }
  // The draw's own depth test against the height map, top down. A blended fragment over a texel no depth-writing pass
  // reached is dropped.
  const int2 target = cb.cascadeOrigin + int2(threadId);
  const float depth = Depth[scratch];
  const float fragment = cb.depthFlip != 0 ? 1.f - depth : depth;
  const float storedHeight = Height[target];
  if (!depthPasses(fragment, storedHeight) || (cb.blendEnabled != 0 && storedHeight > cb.maxHeight))
  {
    return;
  }
  if (cb.depthWrite != 0)
  {
    Height[target] = min(fragment, cb.maxHeight);
  }
  const float3 white = White[scratch].rgb;
  const float3 black = Black[scratch].rgb;
  const float3 response = white - black;
  const float3 ratio = select(response >= cb.minResponse, saturate((plain.rgb - black) / max(response, cb.minResponse)), float3(0.f));

  if (cb.debugOutput == GROUND_RATIO_DEBUG_WRITER)
  {
    // Where the draw writes colour: an opaque draw everywhere it passes, a blended one where its colour responds.
    if (cb.blendEnabled == 0 || any(response >= cb.minResponse))
    {
      Cascade[target] = float4(cb.writerR, cb.writerG, cb.writerB, 1.f);
    }
    return;
  }
  if (cb.debugOutput != 0)
  {
    const float3 shown = cb.debugOutput == GROUND_RATIO_DEBUG_PLAIN ? plain.rgb
                       : cb.debugOutput == GROUND_RATIO_DEBUG_WHITE ? white
                       : cb.debugOutput == GROUND_RATIO_DEBUG_BLACK ? black : response;
    Cascade[target] = float4(encode(saturate(shown)), 1.f);
    return;
  }
  // A blended pass whose forced textures do not reach the texel's colour leaves the cascade as it is.
  if (cb.blendEnabled != 0 && !any(response >= cb.minResponse))
  {
    return;
  }
  // An opaque pass whose forced textures do not reach the texel's colour writes its own plain colour, not black. Where
  // that colour is dark too, the draw got no light, and the paint an earlier bake left stays.
  if (cb.blendEnabled == 0)
  {
    if (all(response < cb.minResponse) && all(plain.rgb < cb.darkPlain) && Cascade[target].a > 0.f)
    {
      return;
    }
    Cascade[target] = float4(encode(any(response >= cb.minResponse) ? ratio : saturate(plain.rgb)), 1.f);
    return;
  }
  const float4 stored = Cascade[target];
  // The cascade holds gamma-encoded colour; a linear draw blends with the decoded texel.
  const float4 dst = cb.srgb != 0 ? float4(pow(saturate(stored.rgb), GROUND_RATIO_GAMMA), stored.a) : stored;
  const float alpha = saturate(plain.a);
  const float4 src = float4(cb.srcColor == GROUND_RATIO_FACTOR_ONE ? ratio * alpha : ratio, alpha);
  float4 result;
  for (uint c = 0; c < 4; ++c)
  {
    const bool colour = c < 3;
    const float fs = blendFactor(colour ? cb.srcColor : cb.srcAlpha, src[c], src.a, dst[c], dst.a);
    const float fd = blendFactor(colour ? cb.dstColor : cb.dstAlpha, src[c], src.a, dst[c], dst.a);
    result[c] = ((cb.writeMask >> c) & 1) != 0 ? saturate(src[c] * fs + dst[c] * fd) : stored[c];
  }
  const float3 encoded = encode(result.rgb);
  Cascade[target] = float4((cb.writeMask & 1) != 0 ? encoded.r : stored.r, (cb.writeMask & 2) != 0 ? encoded.g : stored.g,
                           (cb.writeMask & 4) != 0 ? encoded.b : stored.b, result.a);
}
