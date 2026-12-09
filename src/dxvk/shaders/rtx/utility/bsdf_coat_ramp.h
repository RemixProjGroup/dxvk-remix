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
#pragma once

// The coat weight from the base roughness (documentation/EnergyConservingBsdf.md, "Coat weight sources"), shared by the
// shaders and the unit test. Plain arithmetic only, so it compiles as C++ and Slang alike.

#ifdef __cplusplus
#define BSDF_COAT_RAMP_INLINE inline
#define BSDF_COAT_RAMP_UINT unsigned int
#else
#define BSDF_COAT_RAMP_INLINE
#define BSDF_COAT_RAMP_UINT uint
#endif

// The factor the coat weight is multiplied by for a base perceptual roughness: 1 at and below lower, 0 at and above
// upper, a smoothstep in between. lower >= upper means no ramp (1), which is what a zero-initialised pair gives.
BSDF_COAT_RAMP_INLINE float bsdfCoatRoughnessRamp(float baseRoughness, float lower, float upper)
{
  if (!(lower < upper))
  {
    return 1.0f;
  }

  float t = (baseRoughness - lower) / (upper - lower);
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);

  return 1.0f - t * t * (3.0f - 2.0f * t);
}

// The ramp from the BSDF entry's word 8 (SURFACE_MATERIAL_BSDF_ENTRY_RAMP_WORD): lower bound in the low byte, upper in the high.
BSDF_COAT_RAMP_INLINE float bsdfCoatRoughnessRampFromWord(float baseRoughness, BSDF_COAT_RAMP_UINT rampWord)
{
  return bsdfCoatRoughnessRamp(baseRoughness, float(rampWord & 0xFFu) / 255.0f, float((rampWord >> 8) & 0xFFu) / 255.0f);
}

#undef BSDF_COAT_RAMP_INLINE
#undef BSDF_COAT_RAMP_UINT
