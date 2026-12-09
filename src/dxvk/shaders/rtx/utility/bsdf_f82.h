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

// The F82-tint metal Fresnel of the energy-conserving BSDF (documentation/EnergyConservingBsdf.md, "Metal tint (F82)"),
// shared by the shaders and the unit test. Plain scalar arithmetic only, so it compiles as C++ and Slang alike.
//
// OpenPBR tints a metal's Fresnel with specular_color through Hoffman's F82-tint model: the reflectance at
// mu_bar = 1/7 (about 82 degrees) is the tint times Schlick's, and the curve is Schlick's minus a term that peaks there:
//   F(mu) = Schlick(mu) - b mu (1 - mu)^6,  b = Schlick(mu_bar) (1 - tint) / (mu_bar (1 - mu_bar)^6)
// A white tint gives b = 0, so the Fresnel is Schlick's exactly.
// [Hoffman 2023, "Generalization of Adobe's Fresnel Model"]

#ifdef __cplusplus
#define BSDF_F82_INLINE inline
#define BSDF_F82_SQRT std::sqrt
#else
#define BSDF_F82_INLINE
#define BSDF_F82_SQRT sqrt
#endif

#define BSDF_F82_MU_BAR (1.0f / 7.0f)
// The dielectric F0 assumed beside the metal in a partly metal texel's F0 (bsdfF82TexelCoefficient).
#define BSDF_F82_DIELECTRIC_BASE_REFLECTIVITY (0.04f)

// b for one channel: the base reflectivity (F0), the f90 of the lobe's Schlick and the tint, all in [0, 1].
BSDF_F82_INLINE float bsdfF82Coefficient(float baseReflectivity, float grazingReflectivity, float tint)
{
  const float oneMinusMuBar = 1.0f - BSDF_F82_MU_BAR;
  const float oneMinusMuBar5 = oneMinusMuBar * oneMinusMuBar * oneMinusMuBar * oneMinusMuBar * oneMinusMuBar;
  const float schlickAtMuBar = baseReflectivity + (grazingReflectivity - baseReflectivity) * oneMinusMuBar5;

  return schlickAtMuBar * (1.0f - tint) / (BSDF_F82_MU_BAR * oneMinusMuBar5 * oneMinusMuBar);
}

// The largest b for which Schlick(mu) - b mu (1 - mu)^6 stays at or above 0 for every mu: f90 g(F0 / f90), with g fitted
// to the exact minimum over mu and kept below it (by at most 7 percent). A dark tint on a low F0 would otherwise drive
// the Fresnel below 0 near mu = 1/7.
BSDF_F82_INLINE float bsdfF82MaxCoefficient(float baseReflectivity, float grazingReflectivity)
{
  if (!(grazingReflectivity > 0.0f))
  {
    return 0.0f;
  }

  float ratio = baseReflectivity / grazingReflectivity;
  ratio = ratio < 0.0f ? 0.0f : (ratio > 1.0f ? 1.0f : ratio);

  return grazingReflectivity * (3.7349f + 8.643f * BSDF_F82_SQRT(ratio) + 5.2196f * ratio);
}

// b for one channel of a texel that is metal by metalness, from the texel's F0 (mixed F0 = mix(dielectric F0, metal
// F0, metalness)). OpenPBR tints only the metal lobe, so b is metalness x b(metal F0). Schlick at 1/7 is linear in F0,
// so metalness x Schlick(metal F0, 1/7) is Schlick(mixed F0, 1/7) - (1 - metalness) Schlick(dielectric F0, 1/7), with
// the dielectric F0 taken as 0.04 and the result kept between metalness x Schlick(mixed F0, 1/7) and metalness x f90.
// It is exact for a full metal. b is then capped by bsdfF82MaxCoefficient, so the Fresnel needs no clamp and the
// energy table's F0 A + f90 B - b C is the lobe's albedo.
BSDF_F82_INLINE float bsdfF82TexelCoefficient(float baseReflectivity, float grazingReflectivity, float tint, float metalness)
{
  const float oneMinusMuBar = 1.0f - BSDF_F82_MU_BAR;
  const float oneMinusMuBar5 = oneMinusMuBar * oneMinusMuBar * oneMinusMuBar * oneMinusMuBar * oneMinusMuBar;
  const float schlickAtMuBar = baseReflectivity + (grazingReflectivity - baseReflectivity) * oneMinusMuBar5;
  const float dielectricSchlickAtMuBar =
    BSDF_F82_DIELECTRIC_BASE_REFLECTIVITY + (grazingReflectivity - BSDF_F82_DIELECTRIC_BASE_REFLECTIVITY) * oneMinusMuBar5;

  const float lower = metalness * schlickAtMuBar;
  const float upper = metalness * grazingReflectivity > lower ? metalness * grazingReflectivity : lower;
  float metalShare = schlickAtMuBar - (1.0f - metalness) * dielectricSchlickAtMuBar;
  metalShare = metalShare < lower ? lower : (metalShare > upper ? upper : metalShare);

  const float coefficient = metalShare * (1.0f - tint) / (BSDF_F82_MU_BAR * oneMinusMuBar5 * oneMinusMuBar);
  const float maxCoefficient = bsdfF82MaxCoefficient(baseReflectivity, grazingReflectivity);

  return coefficient < maxCoefficient ? coefficient : maxCoefficient;
}

// The shape of the F82 term, mu (1 - mu)^6, for a cosine mu (clamped to [0, 1], as Schlick's is).
BSDF_F82_INLINE float bsdfF82Basis(float cosine)
{
  const float mu = cosine < 0.0f ? 0.0f : (cosine > 1.0f ? 1.0f : cosine);
  const float complement = 1.0f - mu;
  const float complement3 = complement * complement * complement;

  return mu * complement3 * complement3;
}

// The F82-tint Fresnel for one channel and a cosine (v.h), with the coefficient b (bsdfF82TexelCoefficient). The clamp
// at 0 only matters for an uncapped b.
BSDF_F82_INLINE float bsdfF82Fresnel(float baseReflectivity, float grazingReflectivity, float coefficient, float cosine)
{
  const float mu = cosine < 0.0f ? 0.0f : (cosine > 1.0f ? 1.0f : cosine);
  const float complement = 1.0f - mu;
  const float schlick = baseReflectivity + (grazingReflectivity - baseReflectivity) * (complement * complement * complement * complement * complement);
  const float fresnel = schlick - coefficient * bsdfF82Basis(mu);

  return fresnel > 0.0f ? fresnel : 0.0f;
}

// The hemispherical (cosine-weighted) average of the F82-tint Fresnel, for the multiple-scattering compensation:
// 2 x the integral of mu F(mu) over [0, 1] = F0 + (f90 - F0) / 21 - b / 126.
BSDF_F82_INLINE float bsdfF82AverageFresnel(float baseReflectivity, float grazingReflectivity, float coefficient)
{
  return baseReflectivity + (grazingReflectivity - baseReflectivity) / 21.0f - coefficient / 126.0f;
}

#undef BSDF_F82_INLINE
#undef BSDF_F82_SQRT
