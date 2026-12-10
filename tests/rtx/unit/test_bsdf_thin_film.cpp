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

#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "../../test_utils.h"
#include "../../../src/dxvk/shaders/rtx/utility/bsdf_thin_film.h"

// The OpenPBR thin film of the energy-conserving BSDF (bsdf_thin_film.h, shared with the shaders).
namespace dxvk {
  Logger Logger::s_instance("test_bsdf_thin_film.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    // Unpolarised Fresnel reflectance of one interface with real IORs.
    float fresnel(float outsideIor, float insideIor, float cosine) {
      const float sineSquared = (1.f - cosine * cosine) * (outsideIor / insideIor) * (outsideIor / insideIor);
      if (sineSquared >= 1.f) {
        return 1.f;
      }
      const float cosineInside = std::sqrt(1.f - sineSquared);
      const float rs = (outsideIor * cosine - insideIor * cosineInside) / (outsideIor * cosine + insideIor * cosineInside);
      const float rp = (insideIor * cosine - outsideIor * cosineInside) / (insideIor * cosine + outsideIor * cosineInside);
      return 0.5f * (rs * rs + rp * rp);
    }

    // At thickness 0 the film vanishes: the reflectance is the base's Fresnel under the outside medium. The same holds
    // for any thickness when the film's IOR equals the outside's; when it equals the base's, it is the film's Fresnel.
    void testLimits() {
      for (int channel = 0; channel < 3; ++channel) {
        require(std::abs(bsdfThinFilmChannelSensitivity(0.f, channel) - 1.f) < 1e-5f, "Every channel responds 1 at opd 0.");
      }
      for (float cosine : { 1.f, 0.7f, 0.3f, 0.05f }) {
        for (float baseIor : { 1.2f, 1.5f, 2.4f, 8.f }) {
          for (int channel = 0; channel < 3; ++channel) {
            const float base = fresnel(1.f, baseIor, cosine);
            require(std::abs(bsdfThinFilmReflectance(1.f, 1.5f, baseIor, 0.f, channel, cosine) - base) < 1e-5f,
                    "Thickness 0 is the base's Fresnel reflectance.");
            require(std::abs(bsdfThinFilmReflectance(1.f, 1.f, baseIor, 300.f, channel, cosine) - base) < 1e-5f,
                    "A film with the outside's IOR is invisible.");
            require(std::abs(bsdfThinFilmReflectance(1.f, baseIor, baseIor, 300.f, channel, cosine) - base) < 1e-5f,
                    "A film with the base's IOR is the base.");
          }
        }
      }
      require(std::abs(bsdfThinFilmReflectance(1.f, 1.5f, 1.5f, 0.f, 1, 1.f) - 0.04f) < 1e-6f, "IOR 1.5 at normal incidence is 0.04.");
    }

    // Energy: a non-absorbing film reflects between 0 and 1 everywhere, and thick films fade to the incoherent sum.
    void testRangeAndThickLimit() {
      for (float cosine = 0.01f; cosine <= 1.f; cosine += 0.03f) {
        for (float thickness = 0.f; thickness <= 1500.f; thickness += 11.f) {
          for (float baseIor : { 1.1f, 1.33f, 1.5f, 2.f, 20.f }) {
            for (int channel = 0; channel < 3; ++channel) {
              const float r = bsdfThinFilmReflectance(1.f, 1.5f, baseIor, thickness, channel, cosine);
              require(r >= 0.f && r <= 1.f, "The film reflects between 0 and 1.");
            }
          }
        }
      }
      for (float cosine : { 1.f, 0.5f }) {
        const float r12 = fresnel(1.f, 1.5f, cosine);
        const float cosineFilm = std::sqrt(1.f - (1.f - cosine * cosine) / (1.5f * 1.5f));
        const float r23 = fresnel(1.5f, 1.33f, cosineFilm);
        const float incoherent = (r12 + r23 - 2.f * r12 * r23) / (1.f - r12 * r23);
        // Unpolarised incoherent sum of the polarised ones is close to that of the unpolarised reflectances.
        for (int channel = 0; channel < 3; ++channel) {
          require(std::abs(bsdfThinFilmReflectance(1.f, 1.5f, 1.33f, 4000.f, channel, cosine) - incoherent) < 2e-3f,
                  "A 4000 nm film is the incoherent sum.");
        }
      }
      // Some thickness in the visible range interferes: the three channels differ.
      const float red = bsdfThinFilmReflectance(1.f, 1.5f, 1.33f, 250.f, 0, 1.f);
      const float blue = bsdfThinFilmReflectance(1.f, 1.5f, 1.33f, 250.f, 2, 1.f);
      require(std::abs(red - blue) > 0.01f, "A 250 nm film is iridescent.");
    }

    // The CIE 1931 matching functions, multi-lobe fit of Wyman, Sloan and Shirley 2013.
    float lobe(float wavelength, float mean, float below, float above) {
      const float t = (wavelength - mean) / (wavelength < mean ? below : above);
      return std::exp(-0.5f * t * t);
    }

    // The reference: the Airy reflectance integrated over 380 to 780 nm against the matching functions, converted to
    // linear sRGB and normalised per channel by a white reflector (the same white point as the shader's normalisation).
    void spectralReference(float outsideIor, float filmIor, float baseIor, float thicknessNm, float cosine, float rgb[3]) {
      const float sine1Squared = 1.f - cosine * cosine;
      const float cosine2 = std::sqrt(1.f - sine1Squared * (outsideIor / filmIor) * (outsideIor / filmIor));
      const float cosine3 = std::sqrt(1.f - sine1Squared * (outsideIor / baseIor) * (outsideIor / baseIor));
      const float rs12 = (outsideIor * cosine - filmIor * cosine2) / (outsideIor * cosine + filmIor * cosine2);
      const float rp12 = (filmIor * cosine - outsideIor * cosine2) / (filmIor * cosine + outsideIor * cosine2);
      const float rs23 = (filmIor * cosine2 - baseIor * cosine3) / (filmIor * cosine2 + baseIor * cosine3);
      const float rp23 = (baseIor * cosine2 - filmIor * cosine3) / (baseIor * cosine2 + filmIor * cosine3);
      double xyz[3] = { 0.0, 0.0, 0.0 };
      double white[3] = { 0.0, 0.0, 0.0 };
      for (float wavelength = 380.f; wavelength <= 780.f; wavelength += 1.f) {
        const float x = 1.056f * lobe(wavelength, 599.8f, 37.9f, 31.0f) + 0.362f * lobe(wavelength, 442.0f, 16.0f, 26.7f) -
          0.065f * lobe(wavelength, 501.1f, 20.4f, 26.2f);
        const float y = 0.821f * lobe(wavelength, 568.8f, 46.9f, 40.5f) + 0.286f * lobe(wavelength, 530.9f, 16.3f, 31.1f);
        const float z = 1.217f * lobe(wavelength, 437.0f, 11.8f, 36.0f) + 0.681f * lobe(wavelength, 459.0f, 26.0f, 13.8f);
        const float phaseCosine = std::cos(6.28318530718f / wavelength * 2.f * filmIor * thicknessNm * cosine2);
        float r = 0.f;
        for (int polarisation = 0; polarisation < 2; ++polarisation) {
          const float a = polarisation == 0 ? rs12 : rp12;
          const float b = polarisation == 0 ? rs23 : rp23;
          r += 0.5f * (a * a + b * b + 2.f * a * b * phaseCosine) / (1.f + a * a * b * b + 2.f * a * b * phaseCosine);
        }
        xyz[0] += r * x; xyz[1] += r * y; xyz[2] += r * z;
        white[0] += x; white[1] += y; white[2] += z;
      }
      const double matrix[3][3] = {
        { 3.2404542, -1.5371385, -0.4985314 }, { -0.9692660, 1.8760108, 0.0415560 }, { 0.0556434, -0.2040259, 1.0572252 } };
      for (int channel = 0; channel < 3; ++channel) {
        const double value = matrix[channel][0] * xyz[0] + matrix[channel][1] * xyz[1] + matrix[channel][2] * xyz[2];
        const double whiteValue = matrix[channel][0] * white[0] + matrix[channel][1] * white[1] + matrix[channel][2] * white[2];
        rgb[channel] = float(value / whiteValue);
      }
    }

    // The colour of the film follows the spectral integral: the iridescent cases of the test scene (500 nm, IOR 2 on
    // iron; a thin soap-like film; a film under a coat) within 0.02 per channel at every angle.
    void testSpectralReference() {
      struct Case { float outsideIor, filmIor, baseIor, thicknessNm; };
      const Case cases[] = {
        { 1.f, 2.f, 3.16f, 500.f },   // iron (F0 about 0.27), the test scene's Film_Metal500_IOR2
        { 1.f, 1.5f, 3.16f, 250.f },
        { 1.f, 1.4f, 1.5f, 300.f },   // OpenPBR's default film IOR on a dielectric
        { 1.f, 2.f, 1.5f, 300.f },
        { 1.f, 1.33f, 1.5f, 1200.f },
        { 1.5f, 2.f, 3.16f, 500.f },  // under a coat
      };
      for (const Case& c : cases) {
        for (float degrees = 0.f; degrees <= 85.f; degrees += 5.f) {
          const float cosine = std::cos(degrees * 3.14159265f / 180.f);
          float reference[3];
          spectralReference(c.outsideIor, c.filmIor, c.baseIor, c.thicknessNm, cosine, reference);
          for (int channel = 0; channel < 3; ++channel) {
            const float r = bsdfThinFilmReflectance(c.outsideIor, c.filmIor, c.baseIor, c.thicknessNm, channel, cosine);
            if (std::abs(r - reference[channel]) > 0.02f) {
              std::fprintf(stderr, "film %g on %g under %g, %g nm, %g degrees, channel %d: %g, reference %g\n",
                           c.filmIor, c.baseIor, c.outsideIor, c.thicknessNm, degrees, channel, r, reference[channel]);
              require(false, "The film's colour follows the spectral integral.");
            }
          }
        }
      }
      // The iron case is clearly coloured at 40 degrees (magenta: red and blue well above green), as the reference.
      const float cosine = std::cos(40.f * 3.14159265f / 180.f);
      const float red = bsdfThinFilmReflectance(1.f, 2.f, 3.16f, 500.f, 0, cosine);
      const float green = bsdfThinFilmReflectance(1.f, 2.f, 3.16f, 500.f, 1, cosine);
      const float blue = bsdfThinFilmReflectance(1.f, 2.f, 3.16f, 500.f, 2, cosine);
      require(red > 2.f * green && blue > 1.5f * green, "500 nm of IOR 2 on iron is magenta at 40 degrees.");
    }

    // Under a coat: the light reaches the film refracted by the coat, so a base whose F0 relative to the coat is 0
    // (matched IORs) reflects nothing and shows no total internal reflection at any angle (before, the film saw the
    // air angle in the coat's medium and reflected everything beyond 42 degrees).
    void testUnderCoat() {
      for (float cosine = 0.f; cosine <= 1.f; cosine += 0.01f) {
        const float coatCosine = bsdfThinFilmCosineBelow(1.5f, cosine);
        require(coatCosine >= 0.745f - 1e-3f && coatCosine <= 1.f, "The angle in the coat stays below its critical angle.");
        const float baseIor = bsdfThinFilmBaseIor(1.5f, 0.f);
        for (int channel = 0; channel < 3; ++channel) {
          require(bsdfThinFilmReflectance(1.5f, 1.5f, baseIor, 400.f, channel, coatCosine) < 1e-5f,
                  "A film and base matched to the coat reflect nothing.");
          const float r = bsdfThinFilmReflectance(1.5f, 2.f, baseIor, 400.f, channel, coatCosine);
          require(r >= 0.f && r < 0.5f, "A film under a coat has no total internal reflection.");
        }
      }
      require(std::abs(bsdfThinFilmCosineBelow(1.f, 0.3f) - 0.3f) < 1e-6f, "Without a coat the angle is the air's.");
    }

    void testBaseIor() {
      require(std::abs(bsdfThinFilmBaseIor(1.f, 0.04f) - 1.5f) < 1e-5f, "F0 0.04 is IOR 1.5.");
      require(std::abs(bsdfThinFilmBaseIor(1.f, 0.f) - 1.f) < 1e-6f, "F0 0 is the outside's IOR.");
      require(std::isfinite(bsdfThinFilmBaseIor(1.f, 1.f)), "F0 1 is capped.");
      require(std::abs(fresnel(1.f, bsdfThinFilmBaseIor(1.f, 0.5f), 1.f) - 0.5f) < 1e-5f, "The IOR reproduces its F0.");
    }
  }
}

int main() {
  try {
    dxvk::testLimits();
    dxvk::testRangeAndThickLimit();
    dxvk::testSpectralReference();
    dxvk::testUnderCoat();
    dxvk::testBaseIor();
  } catch (const dxvk::DxvkError& error) {
    std::fprintf(stderr, "%s\n", error.message().c_str());
    return -1;
  }
  std::printf("test_bsdf_thin_film: PASS\n");
  return 0;
}
