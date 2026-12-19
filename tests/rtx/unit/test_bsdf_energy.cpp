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

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../../test_utils.h"
#include "../../../src/dxvk/shaders/rtx/utility/shader_types.h"
#include "../../../src/dxvk/shaders/rtx/utility/f16_conversion.h"
#include "../../../src/dxvk/shaders/rtx/utility/bsdf_energy_table.slangh"
#include "../../../src/dxvk/shaders/rtx/pass/material_args.h"

// Covers the energy-conserving opaque BSDF (rtx.opaqueMaterial.energyConservingBsdf.mode): a C++ mirror of
// shaders/rtx/utility/bsdf_energy.slangh and of its use in opaque_surface_material_interaction.slangh, integrated
// under a uniform white environment (the furnace test of documentation/EnergyConservingBsdf.md).
namespace dxvk {
  Logger Logger::s_instance("test_bsdf_energy.log");

  namespace {
    constexpr float kPi = 3.1415926535897932384626433832795f;

    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    struct SplitSum {
      float a;
      float b;
    };

    SplitSum lookup(float nDotV, float perceptualRoughness) {
      const float maxIndex = float(BSDF_ENERGY_TABLE_SIZE - 1);
      const float x = std::clamp(nDotV, 0.0f, 1.0f) * maxIndex;
      const float y = std::clamp(perceptualRoughness, 0.0f, 1.0f) * maxIndex;
      const uint32_t i = uint32_t(std::min(x, maxIndex - 1.0f));
      const uint32_t j = uint32_t(std::min(y, maxIndex - 1.0f));
      const float fx = x - float(i);
      const float fy = y - float(j);
      auto value = [](uint32_t index, bool high) {
        const uint32_t word = bsdfGgxSplitSumTable[index];
        return f16tof32(high ? word >> 16 : word & 0xffffu);
      };
      auto bilinear = [&](bool high) {
        const uint32_t base = j * BSDF_ENERGY_TABLE_SIZE + i;
        const float top = value(base, high) * (1.0f - fx) + value(base + 1, high) * fx;
        const float bottom = value(base + BSDF_ENERGY_TABLE_SIZE, high) * (1.0f - fx) + value(base + BSDF_ENERGY_TABLE_SIZE + 1, high) * fx;
        return top * (1.0f - fy) + bottom * fy;
      };
      return { bilinear(false), bilinear(true) };
    }

    struct Energy {
      float multipleScatteringFactor;
      float albedo;
    };

    Energy specularEnergy(float f0, float f90, float alpha, float nDotV) {
      const SplitSum s = lookup(nDotV, std::sqrt(alpha));
      const float white = std::max(s.a + s.b, 1e-4f);
      Energy e;
      const float averageFresnel = f0 + (f90 - f0) / 21.0f;
      e.multipleScatteringFactor = 1.0f + averageFresnel * (1.0f - white) / white;
      e.albedo = std::clamp((f0 * s.a + f90 * s.b) * e.multipleScatteringFactor, 0.0f, 1.0f);
      return e;
    }

    // Deterministic low-discrepancy pairs (Hammersley) for the integrals.
    float radicalInverse(uint32_t bits) {
      bits = (bits << 16u) | (bits >> 16u);
      bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
      bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
      bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
      bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
      return float(bits) * 2.3283064365386963e-10f;
    }

    float smithLambda(float alpha, float cosTheta) {
      const float c2 = std::clamp(cosTheta * cosTheta, 1e-12f, 1.0f);
      return 0.5f * (-1.0f + std::sqrt(1.0f + alpha * alpha * (1.0f - c2) / c2));
    }

    // The single-scattering specular albedo with Schlick Fresnel, by visible-normal sampling.
    float singleScatteringAlbedo(float f0, float f90, float alpha, float nDotV, uint32_t samples) {
      const float vx = std::sqrt(1.0f - nDotV * nDotV);
      const float vz = nDotV;
      // Stretched view (isotropic, vy = 0).
      float hx = alpha * vx;
      float hz = vz;
      const float hl = std::sqrt(hx * hx + hz * hz);
      hx /= hl;
      hz /= hl;
      double sum = 0.0;
      for (uint32_t k = 0; k < samples; ++k) {
        const float u1 = (float(k) + 0.5f) / float(samples);
        const float u2 = radicalInverse(k);
        // T1 = (0, 1, 0), T2 = cross(Vh, T1) = (-hz, 0, hx).
        const float r = std::sqrt(u1);
        const float phi = 2.0f * kPi * u2;
        const float t1 = r * std::cos(phi);
        float t2 = r * std::sin(phi);
        const float s = 0.5f * (1.0f + hz);
        t2 = (1.0f - s) * std::sqrt(std::max(0.0f, 1.0f - t1 * t1)) + s * t2;
        const float t3 = std::sqrt(std::max(0.0f, 1.0f - t1 * t1 - t2 * t2));
        const float nhx = -t2 * hz + t3 * hx;
        const float nhy = t1;
        const float nhz = t2 * hx + t3 * hz;
        float mx = alpha * nhx;
        float my = alpha * nhy;
        float mz = std::max(0.0f, nhz);
        const float ml = std::sqrt(mx * mx + my * my + mz * mz);
        mx /= ml;
        my /= ml;
        mz /= ml;
        const float vDotH = vx * mx + vz * mz;
        const float lz = 2.0f * vDotH * mz - vz;
        if (lz <= 0.0f) {
          continue;
        }
        const float lambdaV = smithLambda(alpha, vz);
        const float lambdaL = smithLambda(alpha, lz);
        const float g2OverG1 = (1.0f + lambdaV) / (1.0f + lambdaV + lambdaL);
        const float w = std::pow(1.0f - std::clamp(vDotH, 0.0f, 1.0f), 5.0f);
        sum += g2OverG1 * (f0 + (f90 - f0) * w);
      }
      return float(sum / samples);
    }

    // The furnace value of the energy-conserving BSDF with Lambert diffuse: the compensated specular albedo plus the
    // Lambert albedo times what the specular lobe leaves.
    float furnace(float albedo, float f0, float perceptualRoughness, float nDotV) {
      const float alpha = std::max(perceptualRoughness * perceptualRoughness, 0.0001f);
      const Energy e = specularEnergy(f0, 1.0f, alpha, nDotV);
      const float specular = singleScatteringAlbedo(f0, 1.0f, alpha, nDotV, 1u << 16) * e.multipleScatteringFactor;
      return specular + albedo * (1.0f - e.albedo);
    }

    void testTable() {
      // The white metal's single-scattering albedo (a reference integral, about +-0.01).
      const float roughness[5] = { 0.3f, 0.5f, 0.7f, 0.85f, 1.0f };
      const float nDotV[4] = { 1.0f, 0.7f, 0.4f, 0.2f };
      const float expected[5][4] = {
        { 0.99f, 0.98f, 0.97f, 0.93f },
        { 0.92f, 0.89f, 0.85f, 0.85f },
        { 0.70f, 0.69f, 0.72f, 0.79f },
        { 0.49f, 0.53f, 0.61f, 0.72f },
        { 0.31f, 0.38f, 0.50f, 0.64f },
      };
      for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 4; ++c) {
          const SplitSum s = lookup(nDotV[c], roughness[r]);
          require(std::abs(s.a + s.b - expected[r][c]) <= 0.02f, "The energy table must reproduce the white metal albedo of section 2.2.");
        }
      }
    }

    void testFurnace() {
      const float nDotV[4] = { 1.0f, 0.7f, 0.4f, 0.2f };
      const float metalRoughness[6] = { 0.1f, 0.3f, 0.5f, 0.7f, 0.85f, 1.0f };
      for (float r : metalRoughness) {
        for (float v : nDotV) {
          require(std::abs(furnace(0.0f, 1.0f, r, v) - 1.0f) <= 0.02f, "A white metal must keep its energy.");
        }
      }
      const float f0s[4] = { 0.04f, 0.2f, 0.5f, 0.86f };
      const float dielectricRoughness[4] = { 0.2f, 0.5f, 0.8f, 1.0f };
      for (float f0 : f0s) {
        for (float r : dielectricRoughness) {
          for (float v : nDotV) {
            require(furnace(1.0f, f0, r, v) <= 1.02f, "A white non-metal must not reflect more than it receives.");
          }
        }
      }
    }

    // A C++ mirror (isotropic) of the GGX functions in shaders/rtx/utility/brdf.slangh and sampling.slangh with their
    // clamps, for evalGGXBoundedVndfConsistentDistributionVisibility.
    namespace ggx {
      constexpr float kMaterialEpsilon = 0.00008f;
      constexpr float kMaterialMaximum = 65000.0f;
      constexpr float kFloat16Max = 65504.0f;
      constexpr float kConsistentRoughnessProduct = 1e-4f;

      struct V3 { float x, y, z; };
      V3 normalize(V3 a) { const float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); return { a.x / l, a.y / l, a.z / l }; }
      float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
      float len(float a, float b, float c) { return std::sqrt(a * a + b * b + c * c); }

      float ndf(float a, V3 h) {
        const float p = a * a;
        const V3 d { a * h.x, a * h.y, p * h.z };
        const float body = p / std::max(dot(d, d), 1e-30f);
        return 1.0f / kPi * p * body * body;
      }
      float visibility(float a, V3 l, V3 v) {
        const float il = v.z * len(a * l.x, a * l.y, l.z);
        const float ov = l.z * len(a * v.x, a * v.y, v.z);
        return 1.0f / std::max(2.0f * (il + ov), kMaterialEpsilon);
      }
      float g2(float a, V3 l, V3 v) {
        const float il = v.z * len(a * l.x, a * l.y, l.z);
        const float ov = l.z * len(a * v.x, a * v.y, v.z);
        return 2.0f * l.z * v.z / std::max(il + ov, kMaterialEpsilon);
      }
      float boundK(float a, V3 v) {
        const float s = 1.0f + std::sqrt(v.x * v.x + v.y * v.y);
        const float a2 = a * a, s2 = s * s;
        return (1.0f - a2) * s2 / (s2 + a2 * v.z * v.z);
      }
      float g1(float a, V3 v, float k) {
        const float b = v.z > 0.0f ? k * v.z : v.z;
        return 2.0f * v.z / std::max(b + len(v.z, a * v.x, a * v.y), kMaterialEpsilon);
      }
      float pdf(float a, V3 v, V3 h) {
        const float vh = dot(v, h);
        const float numerator = g1(a, v, boundK(a, v)) * std::max(0.0f, vh) * ndf(a, h);
        const float visibleNdf = std::min(numerator / std::max(v.z, kMaterialEpsilon), kMaterialMaximum);
        return visibleNdf / std::max(4.0f * vh, kMaterialEpsilon);
      }
      // Before the fix: F x D x V, clamped at float16Max before the cosine.
      float evalOld(float a, float fresnel, V3 l, V3 v) {
        return std::min(fresnel * ndf(a, normalize({ l.x + v.x, l.y + v.y, l.z + v.z })) * visibility(a, l, v), kFloat16Max);
      }
      // evalGGXBoundedVndfConsistentDistributionVisibility, clamped as a projected weight as its callers do.
      float evalNew(float a, float fresnel, V3 l, V3 v) {
        const V3 h = normalize({ l.x + v.x, l.y + v.y, l.z + v.z });
        const float dv = a * a >= kConsistentRoughnessProduct
          ? ndf(a, h) * visibility(a, l, v)
          : g2(a, l, v) * pdf(a, v, h) / std::max(g1(a, v, boundK(a, v)) * l.z, 1e-30f);
        return std::min(fresnel * dv, kFloat16Max / std::max(l.z, kMaterialEpsilon));
      }
    }

    // Near roughness 0 the GGX value over its PDF must stay the sampled weight F x G2 / G1 (the furnace's evaluated
    // estimator read 3.98 on a roughness-0 coat at n.v 1 before), and above the threshold the value is the old one.
    // Checked with the furnace's coat (F0 of IOR 1.6, Schlick) and, where its projected weight stays below float16Max,
    // a white metal (F 1, n.v >= 0.4).
    void testLowRoughnessEvalPdf() {
      using namespace ggx;
      const float nDotV[4] = { 1.0f, 0.7f, 0.4f, 0.2f };
      bool oldFails = false;
      const float coatF0 = (0.6f / 2.6f) * (0.6f / 2.6f);
      for (bool metal : { false, true }) {
        for (float a : { 1e-4f, 1e-3f, 4e-3f }) {
          for (float c : nDotV) {
            if (metal && c < 0.4f) {
              continue;
            }
            const V3 v { std::sqrt(1.0f - c * c), 0.0f, c };
            // The mirror direction (the peak) and two directions inside the lobe.
            for (float offset : { 0.0f, 0.5f * a, 2.0f * a }) {
              const V3 l = normalize({ -v.x + offset, offset, v.z });
              const V3 h = normalize({ l.x + v.x, l.y + v.y, l.z + v.z });
              const float fresnel = metal ? 1.0f : coatF0 + (1.0f - coatF0) * std::pow(1.0f - dot(v, h), 5.0f);
              const float expected = fresnel * g2(a, l, v) / g1(a, v, boundK(a, v));
              const float p = pdf(a, v, h);
              const float ratioNew = evalNew(a, fresnel, l, v) * l.z / p;
              require(std::abs(ratioNew / expected - 1.0f) <= 1e-3f, "GGX value over PDF must be F x G2 / G1 near roughness 0.");
              if (std::abs(evalOld(a, fresnel, l, v) * l.z / p / expected - 1.0f) > 0.02f) {
                oldFails = true;
              }
            }
          }
        }
      }
      require(oldFails, "The mirror must reproduce the clamp mismatch the fix removes.");
      // Above the threshold nothing changes.
      for (float a : { 0.01f, 0.09f, 0.5f }) {
        for (float c : nDotV) {
          const V3 v { std::sqrt(1.0f - c * c), 0.0f, c };
          const V3 l = normalize({ -v.x + 0.3f, 0.2f, v.z + 0.1f });
          require(evalNew(a, 1.0f, l, v) == evalOld(a, 1.0f, l, v), "Above the threshold the value must stay D x V.");
        }
      }
    }

    void testArgs() {
      static_assert(sizeof(OpaqueMaterialArgs) == 112, "The opaque material arguments are seven 16-byte rows.");
      const OpaqueMaterialArgs defaults;
      require(defaults.energyConservingBsdfMode == ENERGY_CONSERVING_BSDF_MODE_LEGACY, "The shader default must be Legacy.");
      OpaqueMaterialArgs filled;
      OpaqueMaterialOptions::fillShaderParams(filled);
      require(filled.energyConservingBsdfMode == ENERGY_CONSERVING_BSDF_MODE_ALL, "The option must default to All opaque materials.");
      require(filled.energyConservingBsdfDiffuseRoughnessScale == 0.0f, "The diffuse roughness must default to Lambert.");
      // The shader applies the spec/gloss metal gloss band only while the high value is above the low one.
      require(!(filled.specularMetalGlossHigh > filled.specularMetalGlossLow), "The spec/gloss metal gloss band must default to off.");
    }
  }
}

int main() {
  try {
    // The tests read the options at their code defaults, without config files.
    dxvk::RtxOptionImpl::setInitialized(true);

    dxvk::testTable();
    dxvk::testFurnace();
    dxvk::testLowRoughnessEvalPdf();
    dxvk::testArgs();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
