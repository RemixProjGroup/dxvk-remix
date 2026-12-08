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
#include "spec_gloss_repack.h"

layout(binding = SPEC_GLOSS_REPACK_INPUT)
Sampler2D<float4> Source;

layout(rgba8, binding = SPEC_GLOSS_REPACK_OUTPUT)
RWTexture2D<float4> Repacked;

layout(push_constant)
ConstantBuffer<SpecGlossRepackArgs> cb;

// Repacks a specular map that holds the specular colour in RGB and the gloss in alpha into the layout the opaque
// material reads as a spec/gloss roughness map: the specular level in red, which drives metalness, and the gloss in
// green, which is the smoothness. Both stay in the encoding the game stored them in.
[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 idx : SV_DispatchThreadID) {
  if (any(idx >= cb.extent)) {
    return;
  }

  const float2 uv = (float2(idx) + 0.5) / float2(cb.extent);
  const float4 specular = Source.SampleLevel(uv, 0);
  const float level = max(specular.r, max(specular.g, specular.b));
  Repacked[idx] = float4(level, specular.a, 0.0, 1.0);
}
