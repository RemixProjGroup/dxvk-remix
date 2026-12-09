/*
* Copyright (c) 2025, NVIDIA CORPORATION. All rights reserved.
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
#include "rtx/pass/post_fx/fork_rcas.h"

layout(binding = RCAS_INPUT)
Sampler2D<float4> InColorSampler;

layout(binding = RCAS_OUTPUT)
RWTexture2D<float4> OutColorTexture;

layout(push_constant)
ConstantBuffer<RcasArgs> cb;

float computeLuma(float3 c) {
  return dot(c, float3(0.299f, 0.587f, 0.114f));
}

// The output is a half float target, so results are kept below its largest finite value.
static const float kHalfMax = 65504.0f;

// The input is linear HDR before tone mapping, so the sun and highlights reach thousands.
// Each tap is compressed with a reversible luma tonemap whose knee is the mean luma of the 3x3,
// so sharpening behaves the same at any exposure and the luma of a compressed tap stays below 1.
// That keeps the contrast thresholds meaningful and stops overshoot next to very bright pixels,
// which otherwise goes negative (a black ring after tone mapping) or overflows half floats.
float3 compressHdr(float3 c, float knee) {
  return c / (knee + computeLuma(c));
}

float3 expandHdr(float3 c, float knee) {
  // A compressed luma must stay below 1 for the inverse to exist.
  const float luma = min(computeLuma(c), 1.0f - 1e-6f);
  return knee * c / (1.0f - luma);
}

// Returns a finite, non-negative color.
// NaN channels become 0, and infinite or out of range channels become the half float maximum.
float3 sanitizeHdr(float3 c) {
  float3 result;
  [unroll]
  for (int i = 0; i < 3; ++i) {
    result[i] = isnan(c[i]) ? 0.0f : clamp(c[i], 0.0f, kHalfMax);
  }
  return result;
}

float4 sampleColorClamped(float2 uv, float2 invSize) {
  // Keep all taps inside valid texel centers regardless of external sampler address mode.
  const float2 uvMin = 0.5f * invSize;
  const float2 uvMax = 1.0f - uvMin;
  const float4 color = InColorSampler.SampleLevel(clamp(uv, uvMin, uvMax), 0.0f);
  return float4(sanitizeHdr(color.rgb), color.a);
}

[shader("compute")]
[numthreads(RCAS_TILE_SIZE, RCAS_TILE_SIZE, 1)]
void main(uint2 pixelPos : SV_DispatchThreadID) {
  if (any(pixelPos >= cb.imageSize)) {
    return;
  }

  const float2 uv = (float2(pixelPos) + 0.5f) * cb.invImageSize;
  const float2 step = cb.invImageSize;

  const float4 rawC = sampleColorClamped(uv, cb.invImageSize);
  const float3 rawN = sampleColorClamped(uv + float2(0.0f, -step.y), cb.invImageSize).rgb;
  const float3 rawS = sampleColorClamped(uv + float2(0.0f, step.y), cb.invImageSize).rgb;
  const float3 rawW = sampleColorClamped(uv + float2(-step.x, 0.0f), cb.invImageSize).rgb;
  const float3 rawE = sampleColorClamped(uv + float2(step.x, 0.0f), cb.invImageSize).rgb;
  const float3 rawNw = sampleColorClamped(uv + float2(-step.x, -step.y), cb.invImageSize).rgb;
  const float3 rawNe = sampleColorClamped(uv + float2(step.x, -step.y), cb.invImageSize).rgb;
  const float3 rawSw = sampleColorClamped(uv + float2(-step.x, step.y), cb.invImageSize).rgb;
  const float3 rawSe = sampleColorClamped(uv + float2(step.x, step.y), cb.invImageSize).rgb;

  const float lumaSum = computeLuma(rawC.rgb + rawN + rawS + rawW + rawE + rawNw + rawNe + rawSw + rawSe);
  const float knee = max(lumaSum * (1.0f / 9.0f), 1e-4f);

  const float4 c = float4(compressHdr(rawC.rgb, knee), rawC.a);
  const float3 n = compressHdr(rawN, knee);
  const float3 s = compressHdr(rawS, knee);
  const float3 w = compressHdr(rawW, knee);
  const float3 e = compressHdr(rawE, knee);
  const float3 nw = compressHdr(rawNw, knee);
  const float3 ne = compressHdr(rawNe, knee);
  const float3 sw = compressHdr(rawSw, knee);
  const float3 se = compressHdr(rawSe, knee);

  // Weighted 3x3 blur stabilizes sharpening across diverse upscaler outputs.
  const float3 blur = (4.0f * c.rgb + 2.0f * (n + s + w + e) + (nw + ne + sw + se)) * (1.0f / 16.0f);
  float3 minNeighbor = min(min(min(n, s), min(w, e)), min(min(nw, ne), min(sw, se)));
  float3 maxNeighbor = max(max(max(n, s), max(w, e)), max(max(nw, ne), max(sw, se)));
  minNeighbor = min(minNeighbor, c.rgb);
  maxNeighbor = max(maxNeighbor, c.rgb);

  const float lumaC = computeLuma(c.rgb);
  const float lumaMin = min(min(min(computeLuma(n), computeLuma(s)), min(computeLuma(w), computeLuma(e))),
                            min(min(computeLuma(nw), computeLuma(ne)), min(computeLuma(sw), computeLuma(se))));
  const float lumaMax = max(max(max(computeLuma(n), computeLuma(s)), max(computeLuma(w), computeLuma(e))),
                            max(max(computeLuma(nw), computeLuma(ne)), max(computeLuma(sw), computeLuma(se))));
  const float localContrast = lumaMax - lumaMin;

  // Suppress sharpening on strong edges to avoid halos/ringing, but keep a minimum
  // contribution so the pass remains visible across different upscaler outputs.
  const float edgeSuppression = max(0.35f, 1.0f - smoothstep(0.12f, 0.55f, localContrast));

  // Keep detail enhancement in low/mid-contrast regions.
  const float detail = abs(lumaC - computeLuma(blur));
  const float detailAdapt = saturate(detail / (lumaC + 1e-4f));
  const float strength = cb.sharpness * edgeSuppression * (0.30f + 0.70f * detailAdapt);

  float3 sharpened = c.rgb + strength * (c.rgb - blur);

  // Soft anti-ringing clamp with slight range expansion to avoid texture crunch.
  const float3 range = maxNeighbor - minNeighbor;
  const float3 expand = max(float3(0.01f, 0.01f, 0.01f), 0.125f * range);
  // Undershoot stays within an eighth of the darkest tap, so a pixel next to a very bright one
  // is never pushed toward black.
  const float3 undershoot = min(expand, 0.125f * minNeighbor);
  sharpened = clamp(sharpened, minNeighbor - undershoot, maxNeighbor + expand);

  // Overshoot uses at most a sixteenth of the compressed luma headroom above the brightest tap.
  // Near a very bright pixel the headroom is tiny, so the expanded result stays close to it.
  const float lumaBrightest = max(lumaMax, lumaC);
  const float lumaLimit = lumaBrightest + 0.0625f * (1.0f - lumaBrightest);
  const float lumaSharpened = computeLuma(sharpened);
  if (lumaSharpened > lumaLimit) {
    sharpened *= lumaLimit / lumaSharpened;
  }

  const float3 hdr = min(expandHdr(sharpened, knee), float3(kHalfMax, kHalfMax, kHalfMax));
  OutColorTexture[pixelPos] = float4(hdr, c.a);
}
