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

// The copy passes of the cone maps (POM_CONE_* modes in pom_cone_args.h). Copies read through the source
// view with Load(), so its format, sRGB decode and swizzle give the same value a POM march samples. A 2-channel output
// written to a 1-channel image keeps only its first channel (the height pyramid). Cone values are k / 255 or k / 65535
// already (rounded down by the passes that made them), so writing them to the UNORM G channel keeps them exactly.

#include "rtx/pass/pom_cone/pom_cone_args.h"

layout(binding = POM_CONE_BINDING_SOURCE)
Texture2D<float4> Source;

layout(binding = POM_CONE_BINDING_CONE)
Texture2D<float4> Cone;

layout(binding = POM_CONE_BINDING_OUTPUT)
RWTexture2D<float2> Output;

layout(push_constant)
ConstantBuffer<PomConeCopyArgs> cb;

// Source.r at a texel position, wrapping.
float pomConeLoadWrapped(int2 texel, int2 size)
{
  const int2 wrapped = (texel % size + size) % size;
  return Source.Load(int3(wrapped, 0)).r;
}

// Source.r bilinear at a continuous texel position (texel centres at integers), wrapping.
float pomConeLoadBilinear(float2 position, int2 size)
{
  const float2 base = floor(position);
  const float2 f = position - base;
  const int2 b = int2(base);
  const float h00 = pomConeLoadWrapped(b, size);
  const float h10 = pomConeLoadWrapped(b + int2(1, 0), size);
  const float h01 = pomConeLoadWrapped(b + int2(0, 1), size);
  const float h11 = pomConeLoadWrapped(b + int2(1, 1), size);
  const float top = lerp(h00, h10, f.x);
  const float bottom = lerp(h01, h11, f.x);
  return lerp(top, bottom, f.y);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 threadId : SV_DispatchThreadID)
{
  const uint2 position = cb.origin + threadId;
  if (any(position >= cb.extent))
  {
    return;
  }

  if (cb.mode == POM_CONE_SMOOTH_WALLS)
  {
    // Smooth wall faces: on texels steeper than softenStep (height per texel), the height is averaged along the wall
    // (across the gradient), softenRadius texels either way, so the per-texel grooves a relief march extrudes down a wall
    // merge into one face. The wall keeps its height and place; flatter texels keep theirs.
    const int2 size = max(int2(cb.sourceExtent), int2(1, 1));
    const int2 p = int2(position);
    const float height = pomConeLoadWrapped(p, size);
    const float2 gradient = 0.5f * float2(pomConeLoadWrapped(p + int2(1, 0), size) - pomConeLoadWrapped(p - int2(1, 0), size),
                                          pomConeLoadWrapped(p + int2(0, 1), size) - pomConeLoadWrapped(p - int2(0, 1), size));
    const float slope = length(gradient);
    const float wall = smoothstep(0.5f * cb.softenStep, cb.softenStep, slope);
    float result = height;
    if (wall > 0.0f)
    {
      const float2 along = float2(-gradient.y, gradient.x) / max(slope, 1.0e-12f);
      float sum = height;
      float count = 1.0f;
      const int radius = int(cb.softenRadius);
      for (int k = 1; k <= radius; ++k)
      {
        const float2 offset = along * float(k);
        sum += pomConeLoadBilinear(float2(p) + offset, size);
        sum += pomConeLoadBilinear(float2(p) - offset, size);
        count += 2.0f;
      }
      result = lerp(height, sum / count, wall);
    }
    Output[position] = float2(saturate(result), 0.0f);
    return;
  }

  if (cb.mode == POM_CONE_REDUCE_MAX)
  {
    const int2 last = int2(cb.sourceExtent) - int2(1, 1);
    const int2 base = int2(position) * 2;
    float height = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
      const int2 texel = min(base + int2(i & 1, i >> 1), last);
      height = max(height, Source.Load(int3(texel, 0)).r);
    }
    Output[position] = float2(height, 0.0f);
    return;
  }

  if (cb.mode == POM_CONE_SOFTEN_X || cb.mode == POM_CONE_SOFTEN_Y)
  {
    const int2 size = max(int2(cb.sourceExtent), int2(1, 1));
    int2 axis = int2(1, 0);
    if (cb.mode == POM_CONE_SOFTEN_Y)
    {
      axis = int2(0, 1);
    }
    const int radius = int(cb.softenRadius);
    const float curve = max(cb.softenCurve, 0.05f);
    // Two envelopes: fill (the highest of the neighbours less the drop, raising the ground at the foot of an edge) and
    // cut (the lowest plus the rise, lowering the top of an edge into it). The row pass writes both (R fill, G cut).
    float fill = 0.0f;
    float cut = 1.0f;
    for (int offset = -radius; offset <= radius; ++offset)
    {
      const int2 texel = ((int2(position) + axis * offset) % size + size) % size;
      // The drop at this distance: (offset x step)^curve, a full-height drop at 1 / step texels for every curve.
      const float drop = pow(cb.softenStep * float(abs(offset)), curve);
      const float4 value = Source.Load(int3(texel, 0));
      float fillSource = value.r;
      float cutSource = value.r;
      if (cb.mode == POM_CONE_SOFTEN_Y)
      {
        cutSource = value.g;
      }
      fill = max(fill, fillSource - drop);
      cut = min(cut, cutSource + drop);
    }
    if (cb.mode == POM_CONE_SOFTEN_X)
    {
      Output[position] = float2(saturate(fill), saturate(cut));
      return;
    }
    // Edges lower than softenMinHeight keep their shape. softenCut blends filling the foot (0) with cutting the top (1).
    const float height = Cone.Load(int3(int2(position), 0)).r;
    const float raised = max(height, fill - cb.softenMinHeight);
    const float lowered = min(height, cut + cb.softenMinHeight);
    const float share = saturate(cb.softenCut);
    // Where the top is cut the foot is raised less: the ramp sits between the two, centred on the edge at 0.5.
    const float result = (raised - height) * (1.0f - share) + (lowered - height) * share + height;
    Output[position] = float2(saturate(result), 0.0f);
    return;
  }

  if (cb.mode == POM_CONE_SOFTEN_DOWN)
  {
    const int2 last = int2(cb.sourceExtent) - int2(1, 1);
    const int2 base = int2(position) * 2;
    float sum = 0.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
      sum += Source.Load(int3(min(base + int2(i & 1, i >> 1), last), 0)).r;
    }
    Output[position] = float2(0.25f * sum, 0.0f);
    return;
  }

  const int2 texel = int2(position);
  const float height = Source.Load(int3(texel, int(cb.sourceMip))).r;
  float cone = 0.0f;
  if (cb.mode == POM_CONE_COPY_HEIGHT_CONE)
  {
    cone = Cone.Load(int3(texel, 0)).r;
  }
  else if (cb.mode == POM_CONE_COPY_HEIGHT_COARSE)
  {
    const int shift = int(cb.coarseShift);
    cone = Cone.Load(int3(texel.x >> shift, texel.y >> shift, 0)).r;
  }
  Output[position] = float2(height, cone);
}
