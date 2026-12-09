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

// The OpenPBR thin film of the energy-conserving BSDF (documentation/EnergyConservingBsdf.md, "Thin film"), shared by
// the shaders and the unit test. Plain arithmetic only, so it compiles as C++ and Slang alike.
//
// Airy reflectance of a non-absorbing film of IOR filmIor and thickness thicknessNm between an outside medium and a
// base, both with real IORs:
//   r = (r12 + r23 e^(i phi)) / (1 + r12 r23 e^(i phi)),  phi = k * opd,  opd = 2 filmIor d cos(theta_film)
// per polarisation, averaged over s and p. |r|^2 is a Fourier series in phi, C0 + sum_m 2 Cm cos(m phi), and the
// spectral integration of Belcour and Barla 2017 turns each cos(m k opd) into the colour response of the CIE 1931
// matching functions (their Gaussian fits) at m * opd, converted to linear sRGB (Rec. 709) and normalised per channel
// so that opd 0 is white. Each colour channel keeps its own base IOR (from the channel's F0), so a metal keeps its
// colour at thickness 0, where the result is the base's exact Fresnel reflectance. Thick films fade to the incoherent
// sum as the integral does.
// [Belcour and Barla 2017, "A Practical Extension to Microfacet Theory for the Modeling of Varying Iridescence"]
//
// (Before 2026-12-08 each channel took one wavelength and a 40 nm Gaussian damping instead of the colour matching
// functions: a 500 nm film of IOR 2 on iron lost most of its colour against a spectral reference.)

#ifdef __cplusplus
#define BSDF_THIN_FILM_INLINE inline
#define BSDF_THIN_FILM_SQRT std::sqrt
#define BSDF_THIN_FILM_COS std::cos
#define BSDF_THIN_FILM_EXP std::exp
#else
#define BSDF_THIN_FILM_INLINE
#define BSDF_THIN_FILM_SQRT sqrt
#define BSDF_THIN_FILM_COS cos
#define BSDF_THIN_FILM_EXP exp
#endif

// The film IOR when none is authored: the legacy thin film's (materialIoRThinFilmLayer), not OpenPBR's 1.4, so existing
// thin-film materials change less.
#define BSDF_THIN_FILM_DEFAULT_IOR (1.5f)

// The four Gaussian lobes of the matching functions' spectral response (Belcour and Barla 2017, as in MaterialX's
// mx_eval_sensitivity), for an optical path difference in nm: cos(omega opd) exp(-beta opd^2), 1 at opd 0. X has two
// lobes; their amplitudes are in the channel weights below.
BSDF_THIN_FILM_INLINE float bsdfThinFilmLobe(float omega, float beta, float opd)
{
  return BSDF_THIN_FILM_COS(omega * opd) * BSDF_THIN_FILM_EXP(-beta * opd * opd);
}

BSDF_THIN_FILM_INLINE float bsdfThinFilmLobeX0(float opd) { return bsdfThinFilmLobe(0.0105620345f, 1.70854696e-7f, opd); }
BSDF_THIN_FILM_INLINE float bsdfThinFilmLobeX1(float opd) { return bsdfThinFilmLobe(0.0140737068f, 1.78766171e-7f, opd); }
BSDF_THIN_FILM_INLINE float bsdfThinFilmLobeY(float opd) { return bsdfThinFilmLobe(0.0112802026f, 3.67330884e-7f, opd); }
BSDF_THIN_FILM_INLINE float bsdfThinFilmLobeZ(float opd) { return bsdfThinFilmLobe(0.0138757864f, 2.61035245e-7f, opd); }

// One linear sRGB channel (0 red, 1 green, 2 blue) of the response from the four lobes: the lobe amplitudes (XYZ
// normalised to 1 at opd 0, the equal-energy white) through the XYZ to Rec. 709 matrix row, divided by that row's
// response at opd 0, so each channel's weights sum to 1 and opd 0 is white.
BSDF_THIN_FILM_INLINE float bsdfThinFilmChannelFromLobes(float x0, float x1, float y, float z, int channel)
{
  if (channel == 0)
  {
    return 2.275931f * x0 + 0.413652f * x1 - 1.275526f * y - 0.4140567f * z;
  }
  if (channel == 1)
  {
    return -0.8652895f * x0 - 0.157267f * x1 + 1.978687f * y + 0.04386986f * z;
  }
  return 0.05176555f * x0 + 0.009408423f * x1 - 0.2242517f * y + 1.163078f * z;
}

// The channel's response to cos(k opd), integrated over the spectrum.
BSDF_THIN_FILM_INLINE float bsdfThinFilmChannelSensitivity(float opd, int channel)
{
  return bsdfThinFilmChannelFromLobes(
    bsdfThinFilmLobeX0(opd), bsdfThinFilmLobeX1(opd), bsdfThinFilmLobeY(opd), bsdfThinFilmLobeZ(opd), channel);
}

// The film's cosine for a cosine of incidence in the outside medium, or -1 under total internal reflection.
BSDF_THIN_FILM_INLINE float bsdfThinFilmCosine(float outsideIor, float filmIor, float cosine)
{
  const float cosine1 = cosine < 0.0f ? 0.0f : (cosine > 1.0f ? 1.0f : cosine);
  const float sine2Squared = (1.0f - cosine1 * cosine1) * (outsideIor / filmIor) * (outsideIor / filmIor);

  return sine2Squared >= 1.0f ? -1.0f : BSDF_THIN_FILM_SQRT(1.0f - sine2Squared);
}

// The optical path difference (nm) of one round trip in the film; 0 under total internal reflection.
BSDF_THIN_FILM_INLINE float bsdfThinFilmOpticalPathDifference(float outsideIor, float filmIor, float thicknessNm, float cosine)
{
  const float cosine2 = bsdfThinFilmCosine(outsideIor, filmIor, cosine);

  return cosine2 < 0.0f ? 0.0f : 2.0f * filmIor * thicknessNm * cosine2;
}

// The spectrally integrated reflectance of one polarisation from its two signed amplitude coefficients (the sign is
// the phase shift of 0 or pi) and the channel's sensitivities at 1, 2 and 3 times the optical path difference.
// Orders above 3 take the third order's sensitivity, so opd 0 sums the whole series (the coherent Airy reflectance).
BSDF_THIN_FILM_INLINE float bsdfThinFilmAiry(float r12, float r23, float sensitivity1, float sensitivity2, float sensitivity3)
{
  const float x = -r12 * r23;
  const float transmission12 = 1.0f - r12 * r12;
  // |r|^2 = sum_jk c_j c_k e^(i (j - k) phi), c_0 = r12, c_k = r23 (1 - r12^2) x^(k - 1).
  const float c0 = (r12 * r12 + r23 * r23 - 2.0f * r12 * r12 * r23 * r23) / (1.0f - r12 * r12 * r23 * r23);
  const float c1 = transmission12 * r23 * (r12 + r23 * transmission12 * x / (1.0f - x * x));

  return c0 + 2.0f * c1 * (sensitivity1 + x * sensitivity2 + x * x * sensitivity3 / (1.0f - x));
}

// The film's reflectance for one channel, given the channel's sensitivities at 1, 2 and 3 times the optical path
// difference. cosine is the cosine of the angle of incidence in the outside medium.
BSDF_THIN_FILM_INLINE float bsdfThinFilmReflectanceFromSensitivities(
  float outsideIor, float filmIor, float baseIor, float cosine, float sensitivity1, float sensitivity2, float sensitivity3)
{
  const float cosine1 = cosine < 0.0f ? 0.0f : (cosine > 1.0f ? 1.0f : cosine);
  const float sine1Squared = 1.0f - cosine1 * cosine1;
  const float sine2Squared = sine1Squared * (outsideIor / filmIor) * (outsideIor / filmIor);
  const float sine3Squared = sine1Squared * (outsideIor / baseIor) * (outsideIor / baseIor);

  // Total internal reflection at either interface: nothing is transmitted and nothing is absorbed.
  if (sine2Squared >= 1.0f || sine3Squared >= 1.0f)
  {
    return 1.0f;
  }

  const float cosine2 = BSDF_THIN_FILM_SQRT(1.0f - sine2Squared);
  const float cosine3 = BSDF_THIN_FILM_SQRT(1.0f - sine3Squared);

  const float rs12 = (outsideIor * cosine1 - filmIor * cosine2) / (outsideIor * cosine1 + filmIor * cosine2);
  const float rp12 = (filmIor * cosine1 - outsideIor * cosine2) / (filmIor * cosine1 + outsideIor * cosine2);
  const float rs23 = (filmIor * cosine2 - baseIor * cosine3) / (filmIor * cosine2 + baseIor * cosine3);
  const float rp23 = (baseIor * cosine2 - filmIor * cosine3) / (baseIor * cosine2 + filmIor * cosine3);

  const float reflectance = 0.5f * (
    bsdfThinFilmAiry(rs12, rs23, sensitivity1, sensitivity2, sensitivity3) +
    bsdfThinFilmAiry(rp12, rp23, sensitivity1, sensitivity2, sensitivity3));

  // The matrix's negative weights can take a saturated channel slightly out of range.
  return reflectance < 0.0f ? 0.0f : (reflectance > 1.0f ? 1.0f : reflectance);
}

// The film's reflectance for one channel (0 red, 1 green, 2 blue). The shaders evaluate the lobes once for all three
// channels (opaqueSurfaceMaterialInteractionEvalOpenPbrThinFilm); this is the same arithmetic.
BSDF_THIN_FILM_INLINE float bsdfThinFilmReflectance(
  float outsideIor, float filmIor, float baseIor, float thicknessNm, int channel, float cosine)
{
  const float opd = bsdfThinFilmOpticalPathDifference(outsideIor, filmIor, thicknessNm, cosine);

  return bsdfThinFilmReflectanceFromSensitivities(
    outsideIor, filmIor, baseIor, cosine,
    bsdfThinFilmChannelSensitivity(opd, channel), bsdfThinFilmChannelSensitivity(2.0f * opd, channel),
    bsdfThinFilmChannelSensitivity(3.0f * opd, channel));
}

// The cosine of incidence in the medium above the film for a cosine in air: under a coat (outsideIor above 1) light
// reaches the film refracted by the coat (n sin is kept across parallel layers). The lobes take their directions in
// air, so the film must not see the air angle in the coat's medium (that put total internal reflection at 42 degrees
// under a coat of IOR 1.5).
BSDF_THIN_FILM_INLINE float bsdfThinFilmCosineBelow(float outsideIor, float cosine)
{
  const float cosine1 = cosine < 0.0f ? 0.0f : (cosine > 1.0f ? 1.0f : cosine);
  const float sineSquared = (1.0f - cosine1 * cosine1) / (outsideIor * outsideIor);

  return BSDF_THIN_FILM_SQRT(1.0f - sineSquared);
}

// The IOR of a base from its F0 over an outside medium of IOR outsideIor (the inverse of ((n - 1) / (n + 1))^2),
// with F0 capped below 1 like baseReflectivityToIoR. Under a coat the base's F0 is already relative to the coat
// (opaqueCoatCalcDielectricScale), so outsideIor is the coat's.
BSDF_THIN_FILM_INLINE float bsdfThinFilmBaseIor(float outsideIor, float baseReflectivity)
{
  float root = BSDF_THIN_FILM_SQRT(baseReflectivity < 0.0f ? 0.0f : baseReflectivity);
  root = root > 0.99f ? 0.99f : root;

  return outsideIor * (1.0f + root) / (1.0f - root);
}

// The film IOR from its byte in the BSDF entry (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_THIN_FILM_IOR, (ior - 1) / 2 as unorm8,
// passed as a float in [0, 255]). Byte 0 is no authored IOR: BSDF_THIN_FILM_DEFAULT_IOR.
BSDF_THIN_FILM_INLINE float bsdfThinFilmIorFromByte(float iorByte)
{
  return iorByte > 0.0f ? 1.0f + 2.0f * iorByte / 255.0f : BSDF_THIN_FILM_DEFAULT_IOR;
}

#undef BSDF_THIN_FILM_INLINE
#undef BSDF_THIN_FILM_SQRT
#undef BSDF_THIN_FILM_COS
#undef BSDF_THIN_FILM_EXP
