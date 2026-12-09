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

#include <array>
#include <cmath>
#include <cstddef>
#include <algorithm>
#include <cstring>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"

// The OpenPBR fuzz of the energy-conserving BSDF (documentation/EnergyConservingBsdf.md, "Fuzz"): its USD inputs, the
// BSDF entry words that carry them, and the fuzz lobe.
namespace dxvk {
  Logger Logger::s_instance("test_bsdf_fuzz.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    // Materials without a fuzz keep their content hash (material keys).
    void testKeyNeutralDefaults() {
      require(isHashedOnlyWhenSet("FuzzWeight") && isHashedOnlyWhenSet("FuzzColor") && isHashedOnlyWhenSet("FuzzRoughness"),
              "Every fuzz input must be hashed only when set.");

      OpaqueMaterialData material;
      require(material.getFuzzWeight() == 0.f && material.getFuzzColor() == Vector3(1.f) &&
              material.getFuzzRoughness() == 0.5f,
              "The fuzz defaults are OpenPBR's: no fuzz, white, roughness 0.5.");
      material.setAnisotropyConstant(material.getAnisotropyConstant());
      const XXH64_hash_t base = material.getHash();

      material.setFuzzWeight(0.f);
      material.setFuzzColor(Vector3(1.f));
      material.setFuzzRoughness(0.5f);
      require(material.getHash() == base, "Explicit fuzz defaults must not change a material's key.");

      material.setFuzzWeight(1.f);
      require(material.getHash() != base, "A fuzz must change the key.");
      material.setFuzzWeight(0.f);
      require(material.getHash() == base, "Back at the defaults the key is the original one.");

      material.setFuzzRoughness(2.f);
      require(material.getFuzzRoughness() == 1.f, "The fuzz roughness is clamped to at most 1.");
    }

    RtSubsurfaceMaterial makeEntry() {
      return RtSubsurfaceMaterial {
        kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex,
        Vector3(0.f), 0.f, Vector3(0.f), 0.f, 0.f, 0.f, false };
    }

    // B words 6-7 and the top byte of word 5 (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_FUZZ), as opaqueFuzzCreate decodes them,
    // next to the coat's words in either order.
    void testFuzzWords() {
      RtSubsurfaceMaterial plain = makeEntry();
      plain.setFuzz(0.f, Vector3(1.f), 0.5f);
      require(!plain.hasBsdfEntry(), "Fuzz weight 0 writes nothing.");

      RtSubsurfaceMaterial fuzzy = makeEntry();
      fuzzy.setFuzz(1.f, Vector3(1.f, 0.5f, 0.f), 0.2f);
      require(fuzzy.hasBsdfEntry(), "A fuzz needs the BSDF entry.");
      const auto& words = fuzzy.getBsdfWords();
      constexpr std::size_t w = SURFACE_MATERIAL_BSDF_ENTRY_FUZZ_WORD;
      constexpr std::size_t r = SURFACE_MATERIAL_BSDF_ENTRY_FUZZ_ROUGHNESS_WORD;
      require(words[0] == SURFACE_MATERIAL_BSDF_ENTRY_FLAG_FUZZ, "Only the fuzz flag is set in B word 0.");
      require(words[w + 0] == (255 | (255 << 8)), "Word 6: weight 1 and colour R 1.");
      require(words[w + 1] == (128 | (0 << 8)), "Word 7: colour G 0.5 (128) and B 0.");
      require(words[r] == (51 << 8), "Word 5: fuzz roughness 0.2 (51) in the top byte, no coat darkening.");
      for (std::size_t i = 1; i < words.size(); ++i) {
        if (i != r && i != w && i != w + 1) {
          require(words[i] == 0, "The other B words stay 0.");
        }
      }

      // The coat's darkening shares word 5: both orders keep both bytes.
      RtSubsurfaceMaterial coatFirst = makeEntry();
      coatFirst.setCoat(1.f, 0.f, Vector3(1.f), 1.5f, 1.f);
      coatFirst.setFuzz(1.f, Vector3(1.f), 0.2f);
      RtSubsurfaceMaterial fuzzFirst = makeEntry();
      fuzzFirst.setFuzz(1.f, Vector3(1.f), 0.2f);
      fuzzFirst.setCoat(1.f, 0.f, Vector3(1.f), 1.5f, 1.f);
      require(coatFirst.getBsdfWords()[r] == (255 | (51 << 8)) && fuzzFirst.getBsdfWords()[r] == coatFirst.getBsdfWords()[r],
              "Word 5 keeps the coat darkening (low byte) and the fuzz roughness (top byte).");
      require(coatFirst.getHash() == fuzzFirst.getHash(), "The order of the setters does not matter.");

      // The GPU copy of B: fuzzData is data[0].w and the roughness is the top byte of data[0].z (coatData1).
      std::array<unsigned char, kSurfaceMaterialGPUSize> bytes {};
      std::size_t offset = 0;
      fuzzy.bsdfEntry().writeGPUData(bytes.data(), offset);
      uint32_t coatData1 = 0, fuzzData = 0;
      std::memcpy(&coatData1, bytes.data() + 8, 4);
      std::memcpy(&fuzzData, bytes.data() + 12, 4);
      require((fuzzData & 0xFFu) == 255 && ((fuzzData >> 8) & 0xFFu) == 255 && ((fuzzData >> 16) & 0xFFu) == 128 &&
              (fuzzData >> 24) == 0, "fuzzData is weight, colour R, G, B.");
      require((coatData1 >> 24) == 51, "The fuzz roughness is coatData1's top byte.");

      static_assert((SURFACE_MATERIAL_BSDF_ENTRY_FLAG_FUZZ &
                     (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT | SURFACE_MATERIAL_BSDF_ENTRY_FLAGS_COAT_PER_PIXEL |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR_DIRECT_ONLY |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION | SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR)) == 0,
                    "The fuzz B flag must be free.");
      static_assert(SURFACE_MATERIAL_BSDF_ENTRY_FUZZ_WORD == SURFACE_MATERIAL_BSDF_ENTRY_COAT_WORD + 4,
                    "fuzzData follows coatData1 (B data[0].w).");
      static_assert(SURFACE_MATERIAL_BSDF_ENTRY_FUZZ_ROUGHNESS_WORD == SURFACE_MATERIAL_BSDF_ENTRY_COAT_WORD + 3,
                    "The fuzz roughness is in coatData1's top byte.");
    }

    // Coat and fuzz share the layers flag; no G-buffer flag bit was added for the fuzz.
    void testInteractionFlag() {
      static_assert((OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS & OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_MASK) ==
                    OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS, "The layers flag must survive the G-buffer flag mask.");
      static_assert(OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_MASK == 0x3F, "No G-buffer flag bit was added for the fuzz.");
    }

    // The fuzz lobe of the shader (bsdf_fuzz.slangh), mirrored: the albedo fit stays in [0, 1], the LTC integrates to 1
    // (so the lobe reflects exactly its albedo), and the layering keeps a white fuzz over a white base at 1.
    float fuzzAlbedo(float x, float y) {
      x = std::clamp(x, 1e-4f, 1.f);
      y = std::clamp(y, 0.01f, 1.f);
      const float s = y * (0.0206607f + 1.58491f * y) / (0.0379424f + y * (1.32227f + y));
      const float m = y * (-0.193854f + y * (-1.14885f + y * (1.7932f - 0.95943f * y * y))) / (0.046391f + y);
      const float o = y * (0.000654023f + (-0.0207818f + 0.119681f * y) * y) / (1.26264f + y * (-1.92021f + y));
      return std::clamp(std::exp(-0.5f * ((x - m) / s) * ((x - m) / s)) / (s * std::sqrt(2.f * 3.14159265f)) + o, 0.f, 1.f);
    }

    double ltcIntegral(double x, double y) {
      const double aInv = (2.58126 * x + 0.813703 * y) * y / (1.0 + 0.310327 * x * x + 2.60994 * x * y);
      const double bInv = std::sqrt(1.0 - x) * (y - 1.0) * y * y * y / (0.0000254053 + 1.71228 * x - 1.71506 * x * y + 1.34174 * y * y);
      // Midpoint rule over the hemisphere in (cos theta, phi).
      const int n = 400;
      double sum = 0.0;
      for (int i = 0; i < n; ++i) {
        const double z = (i + 0.5) / n;
        const double r = std::sqrt(1.0 - z * z);
        for (int j = 0; j < n; ++j) {
          const double phi = 2.0 * 3.141592653589793 * (j + 0.5) / n;
          const double wx = r * std::cos(phi), wy = r * std::sin(phi);
          const double ox = aInv * wx + bInv * z, oy = aInv * wy;
          const double lengthSquared = ox * ox + oy * oy + z * z;
          sum += z / 3.141592653589793 * (aInv / lengthSquared) * (aInv / lengthSquared);
        }
      }
      return sum * 2.0 * 3.141592653589793 / (double(n) * n);
    }

    void testFuzzLobe() {
      for (float y = 0.f; y <= 1.f; y += 0.05f) {
        for (float x = 0.f; x <= 1.f; x += 0.05f) {
          const float albedo = fuzzAlbedo(x, y);
          require(albedo >= 0.f && albedo <= 0.8f && std::isfinite(albedo), "The fuzz albedo fit stays in [0, 0.8].");
        }
      }
      require(fuzzAlbedo(0.1f, 1.f) > fuzzAlbedo(1.f, 1.f), "Fuzz reflects more at grazing angles.");

      for (double x : { 0.2, 0.5, 0.9 }) {
        for (double y : { 0.25, 0.5, 1.0 }) {
          require(std::abs(ltcIntegral(x, y) - 1.0) < 0.01, "The fuzz LTC integrates to 1 over the hemisphere.");
        }
      }

      for (float weight : { 0.f, 0.4f, 1.f }) {
        for (float x : { 0.1f, 0.5f, 1.f }) {
          for (float baseAlbedo : { 0.f, 0.5f, 1.f }) {
            const float fuzzReflectance = weight * fuzzAlbedo(x, 0.5f);
            const float total = fuzzReflectance + (1.f - fuzzReflectance) * baseAlbedo;
            require(total <= 1.f + 1e-6f, "Albedo scaling never reflects more than it receives.");
            if (baseAlbedo == 1.f) {
              require(std::abs(total - 1.f) < 1e-6f, "A white fuzz over a white base reflects 1.");
            }
          }
        }
      }
    }
  }
}

int main() {
  try {
    dxvk::testKeyNeutralDefaults();
    dxvk::testFuzzWords();
    dxvk::testInteractionFlag();
    dxvk::testFuzzLobe();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
