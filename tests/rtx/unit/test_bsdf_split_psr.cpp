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
#include <cstddef>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"
#include "../../../src/dxvk/shaders/rtx/pass/material_args.h"
#include "../../../src/dxvk/shaders/rtx/utility/bsdf_f82.h"
#include "../../../src/dxvk/shaders/rtx/utility/bsdf_split_psr.h"

// Split coat PSR (documentation/EnergyConservingBsdf.md, "Split coat PSR"): the selection probability and the PSR
// throughputs the shaders share through bsdf_split_psr.h.
namespace dxvk {
  Logger Logger::s_instance("test_bsdf_split_psr.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    bool approxEqual(float a, float b, float tolerance = 1e-6f) {
      return std::abs(a - b) <= tolerance;
    }

    // The probability is the PSR surface's share of the reflectance, inside [0.25, 0.75].
    void testSelectionProbability() {
      require(approxEqual(bsdfSplitPsrSelectionProbability(1.f, 1.f), 0.5f), "Equal reflectances select each surface half the time.");
      require(approxEqual(bsdfSplitPsrSelectionProbability(0.6f, 0.4f), 0.6f), "Inside the bounds the probability is the PSR share.");
      require(approxEqual(bsdfSplitPsrSelectionProbability(1.f, 0.f), BSDF_SPLIT_PSR_MAX_PROBABILITY), "A lone PSR surface is clamped to the upper bound.");
      require(approxEqual(bsdfSplitPsrSelectionProbability(0.f, 1.f), BSDF_SPLIT_PSR_MIN_PROBABILITY), "A lone kept surface is clamped to the lower bound.");
      require(approxEqual(bsdfSplitPsrSelectionProbability(0.f, 0.f), 0.5f), "Two black surfaces select each half the time.");
      require(approxEqual(bsdfSplitPsrSelectionProbability(0.01f, 1.f), 0.25f), "A faint PSR surface is still selected a quarter of the time.");

      for (float psr : { 0.f, 1e-4f, 0.02f, 0.3f, 1.f, 4.f }) {
        for (float kept : { 0.f, 1e-4f, 0.05f, 0.5f, 1.f }) {
          const float probability = bsdfSplitPsrSelectionProbability(psr, kept);
          require(probability >= BSDF_SPLIT_PSR_MIN_PROBABILITY && probability <= BSDF_SPLIT_PSR_MAX_PROBABILITY,
                  "The probability stays inside its bounds.");

          // One surface per frame, weighted by 1 / pdf: the expectation is the sum of both surfaces' radiance.
          const float psrRadiance = 0.7f;
          const float keptRadiance = 0.2f;
          const float expectation = probability * (psrRadiance / probability) + (1.f - probability) * (keptRadiance / (1.f - probability));
          require(approxEqual(expectation, psrRadiance + keptRadiance, 1e-5f), "Selecting one surface per frame is unbiased.");
        }
      }
    }

    // A pixel is split only where the PSR ray carries at least a quarter of the reflectance. A water coat (F0 0.02)
    // over a street seen from above is not split, and near grazing, where the coat's Fresnel rises, it is.
    void testMinimumShare() {
      require(!bsdfSplitPsrHasEnoughShare(0.f, 0.f), "Two black surfaces are not split.");
      require(!bsdfSplitPsrHasEnoughShare(0.02f, 0.3f), "A water coat at normal incidence over a street is not split.");
      require(bsdfSplitPsrHasEnoughShare(0.5f, 0.3f), "A water coat near grazing over a street is split.");
      require(bsdfSplitPsrHasEnoughShare(0.25f, 0.75f), "The threshold itself splits.");
      require(!bsdfSplitPsrHasEnoughShare(0.24f, 0.76f), "Just below the threshold does not split.");
      require(bsdfSplitPsrHasEnoughShare(0.9f, 0.04f), "A base mirror under a faint rough coat is split.");
      require(BSDF_SPLIT_PSR_MIN_SHARE >= BSDF_SPLIT_PSR_MIN_PROBABILITY,
              "Every split pixel's share is at or above the lower probability bound.");

      for (float psr : { 0.25f, 0.4f, 0.8f }) {
        for (float kept : { 0.f, 0.1f, 0.75f }) {
          if (bsdfSplitPsrHasEnoughShare(psr, kept)) {
            const float probability = bsdfSplitPsrSelectionProbability(psr, kept);
            require(probability >= psr / (psr + kept) - 1e-6f || probability == BSDF_SPLIT_PSR_MAX_PROBABILITY,
                    "The lower bound never raises a split pixel's probability.");
          }
        }
      }
    }

    // The split ray and the kept surface sum to the merged throughput the coat layering gives (opaqueCoatCalcEnergy
    // and the merged PSR attenuation), so splitting moves no energy.
    void testThroughputsMatchMergedLayering() {
      for (float weight : { 0.1f, 0.5f, 1.f }) {
        for (float coatAlbedo : { 0.04f, 0.1f }) {
          for (float baseFresnel : { 0.04f, 0.5f, 0.95f }) {
            for (float tint : { 1.f, 0.6f }) {
              for (float fuzz : { 1.f, 0.8f }) {
                const float coatReflectance = weight * coatAlbedo;
                const float coatTint = 1.f + (tint - 1.f) * weight;
                const float coatTransmission = 1.f - coatReflectance;

                // A rough coat over a base mirror: the PSR ray takes the base, the kept surface the coat lobe.
                const float baseRay = bsdfSplitPsrBaseThroughput(baseFresnel, coatTransmission, coatTint, fuzz);
                const float merged = (baseFresnel * coatTransmission * coatTint + coatReflectance) * fuzz;
                require(approxEqual(baseRay + coatReflectance * fuzz, merged, 1e-6f), "Base mirror ray plus kept coat is the layered whole.");
                require(baseRay <= baseFresnel * fuzz + 1e-6f, "The coat only takes from the base mirror.");

                // A mirror coat: the PSR ray takes w F MS, the kept surface the base under the coat.
                const float coatFresnel = coatAlbedo;
                const float coatRay = bsdfSplitPsrCoatThroughput(weight, coatFresnel, 1.f, fuzz);
                require(approxEqual(coatRay, weight * coatFresnel * fuzz), "The mirror coat ray is w F MS under the fuzz.");
                require(coatRay + coatTransmission * coatTint * baseFresnel * fuzz <= fuzz + 1e-6f,
                        "A mirror coat over a base reflects no more than the fuzz lets through.");
              }
            }
          }
        }
      }

      require(bsdfSplitPsrBaseThroughput(0.f, 1.f, 1.f, 1.f) == 0.f, "A black base mirror has no PSR ray energy.");
      require(bsdfSplitPsrCoatThroughput(0.f, 0.04f, 1.f, 1.f) == 0.f, "No coat weight, no coat ray.");
    }

    // Above a base mirror the kept surface has F0 0, and under a coat its f90 follows F0, so its base Fresnel is 0 at
    // every angle, metal tint included (bsdf_f82.h): the kept surface carries only the coat lobe.
    void testKeptBaseHasNoFresnel() {
      for (float metalness : { 0.f, 0.5f, 1.f }) {
        for (float tint : { 0.f, 0.5f, 1.f }) {
          const float coefficient = bsdfF82TexelCoefficient(0.f, 0.f, tint, metalness);
          require(coefficient == 0.f, "No metal tint term at F0 0 and f90 0.");
          for (float cosine : { 0.f, 1.f / 7.f, 0.5f, 1.f }) {
            require(bsdfF82Fresnel(0.f, 0.f, coefficient, cosine) == 0.f, "The kept base reflects nothing.");
          }
          require(bsdfF82AverageFresnel(0.f, 0.f, coefficient) == 0.f, "The kept base's energy terms are 0.");
        }
      }
    }

    // The interaction flag stays out of the G-buffer and clear of the other flags. The option defaults off and uses
    // a pad of the shader args, so their size does not change.
    void testFlagsAndOption() {
      static_assert((OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_COAT_LOBE_IN_PSR & OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_MASK) == 0,
                    "The coat-lobe-in-PSR flag must not be stored in the G-buffer.");
      static_assert((OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_COAT_LOBE_IN_PSR & 0xFF) != 0,
                    "The coat-lobe-in-PSR flag must fit the 8-bit interaction flags.");
      static_assert(sizeof(OpaqueMaterialArgs) % 16 == 0, "The opaque material args stay 16-byte aligned.");

      require(!EnergyConservingBsdfOptions::enableSplitCoatPsr(),
              "rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr defaults off.");

      OpaqueMaterialArgs args {};
      require(args.enableSplitCoatPsr == 0, "The split coat PSR arg starts off.");
    }
  }
}

int main() {
  try {
    // The tests read the options at their code defaults, without config files.
    dxvk::RtxOptionImpl::setInitialized(true);

    dxvk::testSelectionProbability();
    dxvk::testMinimumShare();
    dxvk::testThroughputsMatchMergedLayering();
    dxvk::testKeptBaseHasNoFresnel();
    dxvk::testFlagsAndOption();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
