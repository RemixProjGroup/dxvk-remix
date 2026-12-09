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
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <initializer_list>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"
#include "../../../src/dxvk/shaders/rtx/utility/bsdf_f82.h"
#include "../../../src/dxvk/shaders/rtx/utility/bsdf_thin_film.h"

// The energy-conserving BSDF: the F82-tint metal Fresnel and the authored thin-film IOR
// (documentation/EnergyConservingBsdf.md, "Metal tint (F82)" and "Thin film").
namespace dxvk {
  Logger Logger::s_instance("test_bsdf_f82.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    float schlick(float baseReflectivity, float grazingReflectivity, float cosine) {
      return baseReflectivity + (grazingReflectivity - baseReflectivity) * std::pow(1.f - cosine, 5.f);
    }

    // A white tint is Schlick's Fresnel exactly, at every angle.
    void testWhiteIsSchlick() {
      for (float baseReflectivity : { 0.04f, 0.5f, 0.8f, 0.95f }) {
        const float coefficient = bsdfF82Coefficient(baseReflectivity, 1.f, 1.f);
        require(coefficient == 0.f, "A white tint has no F82 term.");
        for (float cosine = 0.f; cosine <= 1.f; cosine += 0.01f) {
          const float complement = 1.f - cosine;
          const float expected = baseReflectivity + (1.f - baseReflectivity) * (complement * complement * complement * complement * complement);
          require(std::abs(bsdfF82Fresnel(baseReflectivity, 1.f, coefficient, cosine) - expected) <= 1e-7f,
                  "With b = 0 the F82-tint Fresnel is the Schlick expression.");
        }
      }
    }

    // The defining property: at mu_bar = 1/7 the Fresnel is the tint times Schlick's, and the F82 term peaks there.
    void testTintAtMuBar() {
      for (float baseReflectivity : { 0.5f, 0.8f, 0.95f }) {
        for (float tint : { 0.f, 0.3f, 0.5f, 0.8f, 1.f }) {
          const float coefficient = bsdfF82Coefficient(baseReflectivity, 1.f, tint);
          const float atMuBar = bsdfF82Fresnel(baseReflectivity, 1.f, coefficient, BSDF_F82_MU_BAR);
          require(std::abs(atMuBar - tint * schlick(baseReflectivity, 1.f, BSDF_F82_MU_BAR)) < 1e-5f,
                  "F(1/7) is the tint times Schlick(1/7).");
          require(bsdfF82Fresnel(baseReflectivity, 1.f, coefficient, 1.f) == baseReflectivity,
                  "Normal incidence keeps F0.");
          require(bsdfF82Fresnel(baseReflectivity, 1.f, coefficient, 0.f) == 1.f, "Grazing incidence keeps f90.");
        }
      }
      const float peak = bsdfF82Basis(BSDF_F82_MU_BAR);
      require(peak > bsdfF82Basis(BSDF_F82_MU_BAR - 0.01f) && peak > bsdfF82Basis(BSDF_F82_MU_BAR + 0.01f),
              "The F82 basis mu (1 - mu)^6 peaks at mu = 1/7.");
    }

    // The closed-form hemispherical average used by the multiple-scattering compensation matches the integral
    // 2 x the integral of mu F(mu) over [0, 1], for tints where F stays above 0 (no clamp).
    void testAverageFresnel() {
      for (float baseReflectivity : { 0.5f, 0.8f, 0.95f }) {
        for (float tint : { 0.5f, 0.8f, 1.f }) {
          const float coefficient = bsdfF82Coefficient(baseReflectivity, 1.f, tint);
          constexpr int kSteps = 20000;
          double sum = 0.0;
          for (int i = 0; i < kSteps; ++i) {
            const float mu = (float(i) + 0.5f) / float(kSteps);
            const float fresnel = bsdfF82Fresnel(baseReflectivity, 1.f, coefficient, mu);
            require(fresnel > 0.f, "These tints keep the Fresnel above 0.");
            sum += 2.0 * double(mu) * double(fresnel) / double(kSteps);
          }
          require(std::abs(float(sum) - bsdfF82AverageFresnel(baseReflectivity, 1.f, coefficient)) < 1e-4f,
                  "The average Fresnel is F0 + (f90 - F0) / 21 - b / 126.");
        }
      }
    }

    // The cap keeps the Fresnel at or above 0 for every F0, f90 and tint, and leaves light tints on bright metals alone.
    void testCoefficientCap() {
      for (float baseReflectivity = 0.f; baseReflectivity <= 1.f; baseReflectivity += 0.02f) {
        for (float grazingReflectivity : { 0.1f, 0.5f, 1.f }) {
          const float coefficient = bsdfF82TexelCoefficient(baseReflectivity, grazingReflectivity, 0.f, 1.f);
          require(coefficient <= bsdfF82MaxCoefficient(baseReflectivity, grazingReflectivity), "b is capped.");
          for (float cosine = 0.f; cosine <= 1.f; cosine += 0.001f) {
            const float schlickValue = baseReflectivity + (grazingReflectivity - baseReflectivity) * std::pow(1.f - cosine, 5.f);
            require(schlickValue - coefficient * bsdfF82Basis(cosine) >= -1e-5f,
                    "With the capped b the Fresnel stays at or above 0 without the clamp.");
          }
        }
      }
      for (float baseReflectivity : { 0.5f, 0.8f, 0.95f }) {
        for (float tint : { 0.3f, 0.5f, 0.8f, 1.f }) {
          require(std::abs(bsdfF82TexelCoefficient(baseReflectivity, 1.f, tint, 1.f) - bsdfF82Coefficient(baseReflectivity, 1.f, tint)) <= 1e-5f,
                  "A full metal of F0 0.5 or more with a tint of 0.3 or more keeps the uncapped b.");
        }
      }
      require(bsdfF82TexelCoefficient(0.3f, 1.f, 1.f, 0.5f) == 0.f, "A white tint has no F82 term at any metalness.");
    }

    // A partly metal texel: b is the metal lobe's, metalness x b(metal F0), recovered from the mixed F0 when the
    // dielectric F0 is 0.04, and between metalness x b(mixed F0) and metalness x b(f90) otherwise.
    void testMixedMetalness() {
      for (float metalness : { 0.25f, 0.5f, 0.75f }) {
        for (float base : { 0.6f, 0.9f }) {
          for (float tint : { 0.5f, 0.8f }) {
            const float mixed = 0.04f * (1.f - metalness) + base * metalness;
            const float exact = metalness * bsdfF82Coefficient(base, 1.f, tint);
            require(std::abs(bsdfF82TexelCoefficient(mixed, 1.f, tint, metalness) - exact) <= 1e-4f * exact,
                    "With a dielectric F0 of 0.04 the texel's b is the metal lobe's.");
          }
        }
        // A dielectric F0 of 0.08 instead: the recovered share stays within its bounds.
        const float mixed = 0.08f * (1.f - metalness) + 0.9f * metalness;
        const float coefficient = bsdfF82TexelCoefficient(mixed, 1.f, 0.5f, metalness);
        require(coefficient >= metalness * bsdfF82Coefficient(mixed, 1.f, 0.5f) - 1e-5f &&
                coefficient <= metalness * bsdfF82Coefficient(1.f, 1.f, 0.5f) + 1e-5f,
                "The texel's b stays between metalness x b(mixed F0) and metalness x b(f90).");
      }
    }

    RtSubsurfaceMaterial makeEntry() {
      return RtSubsurfaceMaterial {
        kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex,
        Vector3(0.f), 0.f, Vector3(0.f), 0.f, 0.f, 0.f, false };
    }

    std::array<unsigned char, kSurfaceMaterialGPUSize> gpuBytes(const RtSubsurfaceMaterial& entry) {
      std::array<unsigned char, kSurfaceMaterialGPUSize> bytes {};
      std::size_t offset = 0;
      entry.writeGPUData(bytes.data(), offset);
      require(offset == kSurfaceMaterialGPUSize, "The extension entry stays 64 bytes.");
      return bytes;
    }

    uint16_t word(const std::array<unsigned char, kSurfaceMaterialGPUSize>& bytes, std::size_t index) {
      uint16_t value = 0;
      std::memcpy(&value, bytes.data() + index * 2, sizeof(value));
      return value;
    }

    // The metal tint and the film IOR share B words 10 and 11 (shared_constants.h): R | G << 8, then B | IOR << 8.
    void testEntryWords() {
      RtSubsurfaceMaterial plain = makeEntry();
      plain.setOpenPbr(0.f);

      RtSubsurfaceMaterial white = makeEntry();
      white.setOpenPbr(0.f);
      white.setMetalTint(Vector3(1.f));
      white.setThinFilmIor(BSDF_THIN_FILM_DEFAULT_IOR);
      require(!white.hasMetalTint() && !white.hasThinFilmIor() && white.getBsdfWords() == plain.getBsdfWords(),
              "A white tint and the default film IOR set nothing.");
      require(white.getHash() == plain.getHash(), "They keep the entry's hash.");

      RtSubsurfaceMaterial tinted = makeEntry();
      tinted.setOpenPbr(0.f);
      tinted.setMetalTint(Vector3(1.f, 0.5f, 0.f));
      require(tinted.hasMetalTint() && tinted.hasBsdfEntry(), "A tint sets the flag and the BSDF entry.");
      require(tinted.getHash() != plain.getHash(), "The entry cache must keep tinted entries apart.");
      auto b = gpuBytes(tinted.bsdfEntry());
      require(word(b, 0) == (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR | SURFACE_MATERIAL_BSDF_ENTRY_FLAG_METAL_TINT),
              "B word 0: the OpenPBR and metal tint flags.");
      require(word(b, SURFACE_MATERIAL_BSDF_ENTRY_METAL_TINT_WORD) == (255 | (128 << 8)), "B word 10: tint R 1, G 0.5.");
      require(word(b, SURFACE_MATERIAL_BSDF_ENTRY_METAL_TINT_WORD + 1) == 0, "B word 11: tint B 0, no film IOR.");

      tinted.setThinFilmIor(2.f);
      b = gpuBytes(tinted.bsdfEntry());
      require(word(b, 0) == (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR | SURFACE_MATERIAL_BSDF_ENTRY_FLAG_METAL_TINT |
                             SURFACE_MATERIAL_BSDF_ENTRY_FLAG_THIN_FILM_IOR),
              "B word 0: the three flags.");
      require(word(b, SURFACE_MATERIAL_BSDF_ENTRY_METAL_TINT_WORD) == (255 | (128 << 8)), "The film IOR keeps word 10.");
      require(word(b, SURFACE_MATERIAL_BSDF_ENTRY_METAL_TINT_WORD + 1) == (0 | (128 << 8)),
              "B word 11: tint B 0 kept, IOR 2 as (2 - 1) / 2.");

      RtSubsurfaceMaterial film = makeEntry();
      film.setOpenPbr(0.f);
      film.setThinFilmIor(1.f);
      film.setMetalTint(Vector3(0.f, 0.f, 0.2f));
      b = gpuBytes(film.bsdfEntry());
      require(word(b, SURFACE_MATERIAL_BSDF_ENTRY_METAL_TINT_WORD + 1) == (51 | (1 << 8)),
              "IOR 1 is byte 1, since byte 0 means the default, and the tint keeps the high byte.");

      // The shader reads the four bytes as one uint (the interaction's metalTintData).
      uint32_t metalTintData = 0;
      std::memcpy(&metalTintData, b.data() + SURFACE_MATERIAL_BSDF_ENTRY_METAL_TINT_WORD * 2, sizeof(metalTintData));
      require((metalTintData & 0xFFu) == 0 && ((metalTintData >> 16) & 0xFFu) == 51 && (metalTintData >> 24) == 1,
              "The shader's byte order: R, G, B, IOR.");
    }

    // The film IOR byte: 0 is the default, other bytes decode to within half a step of the authored IOR. IOR 1 itself
    // is raised to byte 1, one step above it.
    void testFilmIorByte() {
      require(bsdfThinFilmIorFromByte(0.f) == BSDF_THIN_FILM_DEFAULT_IOR, "Byte 0 is the default IOR.");
      require(std::abs(bsdfThinFilmIorFromByte(1.f) - (1.f + 2.f / 255.f)) < 1e-6f, "Byte 1 is the lowest IOR.");
      for (float ior = 1.05f; ior <= 3.f; ior += 0.05f) {
        const float iorByte = std::max(std::round((ior - 1.f) / 2.f * 255.f), 1.f);
        require(std::abs(bsdfThinFilmIorFromByte(iorByte) - ior) <= 1.f / 255.f + 1e-5f,
                "The film IOR round-trips to 8-bit precision.");
      }
    }

    void testMaterialInput() {
      require(isHashedOnlyWhenSet("ThinFilmIor"), "The film IOR must be hashed only when set (key-neutral at its default).");
      OpaqueMaterialData material;
      require(material.getThinFilmIor() == 1.5f, "The film IOR defaults to 1.5.");
      material.setAnisotropyConstant(material.getAnisotropyConstant());
      const XXH64_hash_t base = material.getHash();
      material.setThinFilmIor(1.5f);
      require(material.getHash() == base, "An explicit default film IOR must not change a material's key.");
      material.setThinFilmIor(2.f);
      require(material.getHash() != base, "An authored film IOR changes the key.");
      material.setThinFilmIor(5.f);
      require(material.getThinFilmIor() == 3.f, "The film IOR is clamped to at most 3.");
    }
  }
}

int main() {
  try {
    dxvk::testWhiteIsSchlick();
    dxvk::testTintAtMuBar();
    dxvk::testAverageFresnel();
    dxvk::testCoefficientCap();
    dxvk::testMixedMetalness();
    dxvk::testEntryWords();
    dxvk::testFilmIorByte();
    dxvk::testMaterialInput();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
