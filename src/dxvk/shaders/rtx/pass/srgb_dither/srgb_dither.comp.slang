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
#include "rtx/pass/srgb_dither/srgb_dither.h"
#include "rtx/pass/tonemap/tonemapping.slangh"
#include "rtx/pass/tonemap/tonemapping_noise.slangh"
#include "rtx/utility/color.slangh"

[[vk::binding(SRGB_DITHER_BLUE_NOISE_TEXTURE_INPUT)]]
Texture2DArray BlueNoise;

[[vk::binding(SRGB_DITHER_COLOR_INPUT_OUTPUT)]]
RWTexture2D<float4> InOutColorBuffer;

[[vk::binding(SRGB_DITHER_INVERSE_RAMP_INPUT)]]
ConstantBuffer<SRGBDitherInverseRamp> InverseRamp;

layout(push_constant)
ConstantBuffer<SRGBDitherArgs> cb;

// Undoes the game's gamma ramp on a display-encoded colour.
float3 undoGammaRamp(float3 color)
{
  const float3 position = saturate(color) * 255.0f;
  const uint3 low = min(uint3(position), uint3(254u));
  const float3 a = float3(InverseRamp.entries[low.r].r, InverseRamp.entries[low.g].g, InverseRamp.entries[low.b].b);
  const float3 b = float3(InverseRamp.entries[low.r + 1u].r, InverseRamp.entries[low.g + 1u].g, InverseRamp.entries[low.b + 1u].b);
  return lerp(a, b, position - float3(low));
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint2 threadId : SV_DispatchThreadID)
{
  if (any(threadId >= uint2(imageSize(InOutColorBuffer))))
  {
    return;
  }

  const float3 inputColor = imageLoad(InOutColorBuffer, threadId).xyz;

  if (cb.hdrOutput != 0)
  {
    // HDR10 output: the back buffer is float and gamma encoded like SDR, so the game's UI composites
    // over it unchanged. Its 1.0 is UI white (rtx.tonemap.hdrUiNits): the scene, relative to paper
    // white here, is scaled by paper white / UI nits so it still lands at paper white. Values above
    // 1 are highlights. The present blit decodes this, converts to BT.2020, encodes PQ with 1.0 at
    // the UI nits, and dithers at the swap chain's 10-bit precision.
    const float3 linearColor = max(inputColor, float3(0.0f)) * cb.hdrSceneScale;
    const float3 encoded = (cb.performSRGBConversion > 0) ? linearToGamma(linearColor) : linearColor;
    InOutColorBuffer[threadId] = float4(encoded, 1.0f);
    return;
  }

  float3 gammaColor = (cb.performSRGBConversion > 0) ? linearToGamma(inputColor) : inputColor;
  if (cb.undoGammaRamp != 0)
  {
    gammaColor = undoGammaRamp(gammaColor);
  }

  // Apply dithering as the last step before output to break up banding artifacts.
  // Dithering is performed in gamma space (when SRGB conversion is enabled) so the
  // perceptual error is approximately one 8-bit unorm step.
  const float3 ditheredColor = ditherTo8Bit(
    gammaColor,
    threadId,
    cb.frameIndex,
    cb.ditherMode != ditherModeNone,
    cb.ditherMode == ditherModeSpatialTemporal
  );

  InOutColorBuffer[threadId] = float4(saturate(ditheredColor), 1.0f);
}
