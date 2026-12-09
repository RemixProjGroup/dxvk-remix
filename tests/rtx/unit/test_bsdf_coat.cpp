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
#include <cstring>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"
#include "../../../src/dxvk/shaders/rtx/utility/bsdf_coat_ramp.h"

// The OpenPBR coat of the energy-conserving BSDF (documentation/EnergyConservingBsdf.md, "Coat"): its USD inputs and
// the BSDF entry words that carry them.
namespace dxvk {
  Logger Logger::s_instance("test_bsdf_coat.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    // The coat inputs default to dev's clear coat (white, IOR 1.5, no darkening) and do not change existing keys.
    void testKeyNeutralDefaults() {
      require(isHashedOnlyWhenSet("CoatColor") && isHashedOnlyWhenSet("CoatIor") && isHashedOnlyWhenSet("CoatDarkening"),
              "Every coat input must be hashed only when set.");

      OpaqueMaterialData material;
      require(material.getCoatColor() == Vector3(1.f) && material.getCoatIor() == 1.5f && material.getCoatDarkening() == 0.f,
              "The coat defaults are dev's clear coat: white, IOR 1.5, no darkening (not OpenPBR's 1.6 and 1).");
      material.setAnisotropyConstant(material.getAnisotropyConstant());
      const XXH64_hash_t base = material.getHash();

      material.setCoatColor(Vector3(1.f));
      material.setCoatIor(1.5f);
      material.setCoatDarkening(0.f);
      require(material.getHash() == base, "Explicit defaults must not change a material's key.");

      material.setCoatIor(1.6f);
      require(material.getHash() != base, "A non-default coat IOR must change the key.");
      material.setCoatIor(1.5f);
      material.setCoatDarkening(1.f);
      require(material.getHash() != base, "A coat darkening must change the key.");
      material.setCoatDarkening(0.f);
      material.setCoatColor(Vector3(1.f, 0.5f, 0.25f));
      require(material.getHash() != base, "A coat colour must change the key.");
      material.setCoatColor(Vector3(1.f));
      require(material.getHash() == base, "Back at the defaults the key is the original one.");

      material.setCoatIor(0.5f);
      require(material.getCoatIor() == 1.f, "The coat IOR is clamped to at least 1.");
      material.setCoatDarkening(2.f);
      require(material.getCoatDarkening() == 1.f, "The coat darkening is clamped to at most 1.");
    }

    RtSubsurfaceMaterial makeEntry() {
      return RtSubsurfaceMaterial {
        kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex,
        Vector3(0.f), 0.f, Vector3(0.f), 0.f, 0.f, 0.f, false };
    }

    // B words 2-5 (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT), as opaqueCoatCreate decodes them.
    void testCoatWords() {
      RtSubsurfaceMaterial coated = makeEntry();
      coated.setCoat(1.f, 0.2f, Vector3(1.f, 0.5f, 0.f), 1.6f, 0.75f);

      require(coated.hasBsdfEntry(), "OpenPBR coat inputs need the BSDF entry.");
      const auto& words = coated.getBsdfWords();
      constexpr std::size_t w = SURFACE_MATERIAL_BSDF_ENTRY_COAT_WORD;
      require(words[0] == SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT, "Only the coat flag is set in B word 0.");
      require(words[w + 0] == (255 | (51 << 8)), "Word 2: weight 1 and perceptual roughness 0.2 (51).");
      require(words[w + 1] == (255 | (128 << 8)), "Word 3: colour R 1 and G 0.5 (128).");
      // (1.6 - 1) / 2 = 0.3, 77 as unorm8.
      require(words[w + 2] == (0 | (77 << 8)), "Word 4: colour B 0 and the IOR byte 77.");
      require(words[w + 3] == 191, "Word 5: darkening 0.75 (191), top byte reserved.");
      for (std::size_t i = 1; i < words.size(); ++i) {
        if (i < w || i > w + 3) {
          require(words[i] == 0, "The other B words stay 0.");
        }
      }

      // The GPU copy of B holds the words as they are: coatData0 and coatData1 are B's data[0].y and .z.
      std::array<unsigned char, kSurfaceMaterialGPUSize> bytes {};
      std::size_t offset = 0;
      coated.bsdfEntry().writeGPUData(bytes.data(), offset);
      uint32_t coatData0 = 0, coatData1 = 0;
      std::memcpy(&coatData0, bytes.data() + 4, 4);
      std::memcpy(&coatData1, bytes.data() + 8, 4);
      require((coatData0 & 0xFFu) == 255 && ((coatData0 >> 8) & 0xFFu) == 51, "coatData0 starts with weight and roughness.");
      const float ior = 1.f + 2.f * float((coatData1 >> 8) & 0xFFu) / 255.f;
      require(std::abs(ior - 1.6f) < 0.005f, "The coat IOR decodes within a byte of its input.");

      // The shader's defaults for a coat without these inputs (opaqueSurfaceMaterialLoadCoatWords) are what setCoat
      // writes for white, 1.5 and no darkening.
      RtSubsurfaceMaterial plainCoat = makeEntry();
      plainCoat.setCoat(0.5f, 0.1f, Vector3(1.f), 1.5f, 0.f);
      require(plainCoat.getBsdfWords()[w + 1] == 0xFFFF, "Default colour R and G are white.");
      require(plainCoat.getBsdfWords()[w + 2] == (0xFF | (64 << 8)), "Default colour B is white and IOR 1.5 is byte 64.");
      require(plainCoat.getBsdfWords()[w + 3] == 0, "Default darkening is 0.");
      require(plainCoat.getHash() != coated.getHash(), "The entry cache must keep different coats apart.");

      static_assert((SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT &
                     (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR_DIRECT_ONLY |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR)) == 0,
                    "The coat B flag must be free.");
      static_assert(SURFACE_MATERIAL_BSDF_ENTRY_COAT_WORD + 3 < SURFACE_MATERIAL_BSDF_ENTRY_DIELECTRIC_SPECULAR_WORD,
                    "The coat words stay below the dielectric F0 words.");
      static_assert(SURFACE_MATERIAL_BSDF_ENTRY_COAT_WORD % 2 == 0,
                    "coatData0 must start on a 32-bit boundary of the entry.");
    }

    // The coat weight sources (documentation/EnergyConservingBsdf.md, "Coat weight sources"): their USD inputs do not
    // change keys at their defaults, and B words 1, 8 and 9 with flags 2 and 3 carry them.
    void testCoatWeightSources() {
      require(isHashedOnlyWhenSet("CoatWeightTextureChannel") && isHashedOnlyWhenSet("CoatRoughnessRampMin") &&
              isHashedOnlyWhenSet("CoatRoughnessRampMax"), "Every coat weight constant must be hashed only when set.");
      OpaqueMaterialData material;
      material.setAnisotropyConstant(material.getAnisotropyConstant());
      const XXH64_hash_t base = material.getHash();
      material.setCoatWeightTextureChannel(0);
      material.setCoatRoughnessRampMin(0.f);
      material.setCoatRoughnessRampMax(0.f);
      require(material.getHash() == base, "Explicit defaults must not change a material's key.");
      material.setCoatRoughnessRampMax(0.5f);
      require(material.getHash() != base, "A ramp must change the key.");
      material.setCoatRoughnessRampMax(0.f);
      material.setCoatWeightTextureChannel(3);
      require(material.getHash() != base, "A channel must change the key.");

      // Nothing to do: no texture and an empty ramp set nothing, so no BSDF entry.
      RtSubsurfaceMaterial none = makeEntry();
      none.setCoatWeightSources(kSurfaceMaterialInvalidTextureIndex, 2, 0.5f, 0.5f);
      require(!none.hasBsdfEntry() && !none.hasPerPixelCoatWeight(), "Without a texture or a ramp the coat weight is the material's.");

      RtSubsurfaceMaterial textured = makeEntry();
      textured.setCoatWeightSources(37, 2, 0.f, 0.f);
      const auto& tw = textured.getBsdfWords();
      require(tw[0] == SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT_WEIGHT_TEXTURE, "A texture sets only its flag.");
      require(tw[SURFACE_MATERIAL_BSDF_ENTRY_WEIGHT_TEXTURE_WORD] == 37 && tw[SURFACE_MATERIAL_BSDF_ENTRY_WEIGHT_CHANNEL_WORD] == 2,
              "Word 1 is the texture index, word 9 the channel.");
      require(textured.hasPerPixelCoatWeight(), "A texture makes the coat weight per pixel.");
      uint32_t reported = 0, count = 0;
      textured.forEachTextureIndex([&](uint32_t index) {
        if (index == 37) {
          ++reported;
        }
        ++count;
      });
      require(reported == 1, "The entry that owns the BSDF entry reports the coat-weight texture once (retain and release).");
      textured.bsdfEntry().forEachTextureIndex([&](uint32_t) { require(false, "The BSDF entry itself reports no texture."); });

      RtSubsurfaceMaterial ramped = makeEntry();
      ramped.setCoatWeightSources(kSurfaceMaterialInvalidTextureIndex, 0, 0.2f, 0.6f);
      const auto& rw = ramped.getBsdfWords();
      require(rw[0] == SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT_ROUGHNESS_RAMP, "A ramp sets only its flag.");
      require(rw[SURFACE_MATERIAL_BSDF_ENTRY_RAMP_WORD] == (51 | (153 << 8)), "Word 8: lower 0.2 (51), upper 0.6 (153).");
      require(ramped.getHash() != textured.getHash(), "The entry cache must keep different sources apart.");

      // The ramp: full weight below the lower bound, none above the upper, smooth between; off when lower >= upper.
      require(bsdfCoatRoughnessRamp(0.1f, 0.2f, 0.6f) == 1.f, "Below the lower bound the coat keeps its weight.");
      require(bsdfCoatRoughnessRamp(0.7f, 0.2f, 0.6f) == 0.f, "Above the upper bound the coat has no weight.");
      require(std::abs(bsdfCoatRoughnessRamp(0.4f, 0.2f, 0.6f) - 0.5f) < 1e-5f, "Halfway the smoothstep is a half.");
      require(bsdfCoatRoughnessRamp(0.9f, 0.5f, 0.5f) == 1.f && bsdfCoatRoughnessRamp(0.9f, 0.f, 0.f) == 1.f,
              "An empty ramp leaves the weight alone.");
      require(std::abs(bsdfCoatRoughnessRampFromWord(0.7f, rw[SURFACE_MATERIAL_BSDF_ENTRY_RAMP_WORD])) < 1e-6f,
              "The word decodes to the same ramp.");

      static_assert((SURFACE_MATERIAL_BSDF_ENTRY_FLAGS_COAT_PER_PIXEL &
                     (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_COAT | SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR_DIRECT_ONLY |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION | SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR)) == 0,
                    "The coat weight source flags must be free.");
      static_assert(SURFACE_MATERIAL_BSDF_ENTRY_WEIGHT_TEXTURE_WORD == 1 && SURFACE_MATERIAL_BSDF_ENTRY_RAMP_WORD == 8 &&
                    SURFACE_MATERIAL_BSDF_ENTRY_WEIGHT_CHANNEL_WORD == 9,
                    "The shader reads word 1 as data[0].x >> 16 and words 8 and 9 as data[1].x.");
    }

    // The layers flag survives the G-buffer and does not collide with the other interaction flags.
    void testInteractionFlag() {
      static_assert((OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS & OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_MASK) ==
                    OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_LAYERS, "The layers flag must survive the G-buffer flag mask.");
    }

    // The OpenPBR coat's energy and IOR terms, as opaque_surface_material_interaction.slangh computes them.
    void testCoatTerms() {
      const auto averageFresnel = [](float ior) { return (ior - 1.f) / (4.08567f + 1.00071f * ior); };
      // Kulla and Conty's fit: the hemispherical average of the dielectric Fresnel for IOR 1.5 is about 0.0895 (the exact average is about 0.092).
      require(std::abs(averageFresnel(1.5f) - 0.0895f) < 0.001f, "The average Fresnel fit at IOR 1.5 is about 0.0895.");
      require(averageFresnel(1.f) == 0.f, "A coat of IOR 1 reflects nothing.");

      // opaqueCoatCalcDielectricScale: a coat with the base's IOR removes the base's dielectric reflection.
      const auto dielectricScale = [](float coatIor, float weight, float f0) {
        const float baseIor = (1.f + std::sqrt(f0)) / (1.f - std::sqrt(f0));
        const float eta = baseIor + (std::max(baseIor / coatIor, coatIor / baseIor) - baseIor) * weight;
        const float r = (eta - 1.f) / (eta + 1.f);
        return r * r / f0;
      };
      require(dielectricScale(1.5f, 1.f, 0.04f) < 1e-6f, "A full coat of the base's IOR removes the base's F0.");
      require(std::abs(dielectricScale(1.5f, 0.f, 0.04f) - 1.f) < 1e-5f, "Weight 0 leaves the base's F0.");

      // opaqueCoatCalcDarkening: a white base keeps its albedo.
      const float ior = 1.5f;
      const float internalReflectance = 1.f - (1.f - averageFresnel(ior)) / (ior * ior);
      require(std::abs((1.f - internalReflectance) / (1.f - 1.f * internalReflectance) - 1.f) < 1e-6f,
              "Darkening keeps a white base white.");
      require((1.f - internalReflectance) / (1.f - 0.5f * internalReflectance) < 1.f, "Darkening darkens a grey base.");
    }
  }
}

int main() {
  try {
    dxvk::testKeyNeutralDefaults();
    dxvk::testCoatWords();
    dxvk::testCoatWeightSources();
    dxvk::testInteractionFlag();
    dxvk::testCoatTerms();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
