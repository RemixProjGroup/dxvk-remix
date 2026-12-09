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

// Split coat PSR (documentation/EnergyConservingBsdf.md, "Split coat PSR"), shared by the shaders and the unit test.
// Plain arithmetic only, so it compiles as C++ and Slang alike.

#ifdef __cplusplus
#define BSDF_SPLIT_PSR_INLINE inline
#else
#define BSDF_SPLIT_PSR_INLINE
#endif

// The bounds of the probability that the PSR surface is the one integrated in a frame. Without them a faint surface
// would be lit once in many frames at a large weight, and a light's glint on it would sparkle.
#define BSDF_SPLIT_PSR_MIN_PROBABILITY 0.25f
#define BSDF_SPLIT_PSR_MAX_PROBABILITY 0.75f

// The least share of the pixel's reflectance the PSR ray must carry for the pixel to be split. Below it the pixel takes
// no PSR: a faint mirror lobe (a water coat seen near normal incidence reflects about 2%) would otherwise move the
// surface that carries most of the light out of the primary surface's lighting and denoising.
// It equals the lower probability bound, so that bound is never reached.
#define BSDF_SPLIT_PSR_MIN_SHARE 0.25f

// True when the PSR ray carries at least BSDF_SPLIT_PSR_MIN_SHARE of the two surfaces' reflectance (luminances).
BSDF_SPLIT_PSR_INLINE bool bsdfSplitPsrHasEnoughShare(float psrReflectance, float keptReflectance)
{
  const float sum = psrReflectance + keptReflectance;

  return sum > 0.0f && psrReflectance >= BSDF_SPLIT_PSR_MIN_SHARE * sum;
}

// The probability that a split pixel integrates its PSR surface: the PSR ray's share of the two surfaces' reflectances
// (luminances), clamped to the bounds above. The other surface is integrated with 1 minus this.
// Returns 0.5 when both reflectances are 0.
BSDF_SPLIT_PSR_INLINE float bsdfSplitPsrSelectionProbability(float psrReflectance, float keptReflectance)
{
  const float sum = psrReflectance + keptReflectance;

  if (!(sum > 0.0f))
  {
    return 0.5f;
  }

  const float share = psrReflectance / sum;

  return share < BSDF_SPLIT_PSR_MIN_PROBABILITY ? BSDF_SPLIT_PSR_MIN_PROBABILITY :
    (share > BSDF_SPLIT_PSR_MAX_PROBABILITY ? BSDF_SPLIT_PSR_MAX_PROBABILITY : share);
}

// The throughput of the PSR ray along the base mirror under a rough coat: the base's Fresnel times what the coat and
// fuzz let through (coatTransmission = 1 - w E_coat, coatTint = mix(1, coat colour, w), fuzzTransmission = 1 - w_f E_fuzz).
BSDF_SPLIT_PSR_INLINE float bsdfSplitPsrBaseThroughput(
  float baseFresnel, float coatTransmission, float coatTint, float fuzzTransmission)
{
  return baseFresnel * coatTransmission * coatTint * fuzzTransmission;
}

// The throughput of the PSR ray along a mirror coat: w F_coat MS_coat times what the fuzz lets through.
BSDF_SPLIT_PSR_INLINE float bsdfSplitPsrCoatThroughput(
  float coatWeight, float coatFresnel, float coatMultipleScattering, float fuzzTransmission)
{
  return coatWeight * coatFresnel * coatMultipleScattering * fuzzTransmission;
}

#undef BSDF_SPLIT_PSR_INLINE
