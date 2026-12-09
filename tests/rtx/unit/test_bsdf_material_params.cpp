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

// The per-material opt-in and OpenPBR base inputs of the energy-conserving BSDF (documentation/EnergyConservingBsdf.md).
namespace dxvk {
  Logger Logger::s_instance("test_bsdf_material_params.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    // Materials that do not use the new inputs keep their content hash (material keys): the inputs fold in only when
    // they differ from the defaults.
    void testKeyNeutralDefaults() {
      require(isHashedOnlyWhenSet("BsdfModel") && isHashedOnlyWhenSet("SpecularWeight") &&
              isHashedOnlyWhenSet("SpecularColor") && isHashedOnlyWhenSet("SpecularIor") &&
              isHashedOnlyWhenSet("DiffuseRoughness"),
              "Every OpenPBR input must be hashed only when set.");

      OpaqueMaterialData material;
      require(material.getBsdfModel() == 0 && material.getSpecularWeight() == 1.f &&
              material.getSpecularColor() == Vector3(1.f) && material.getSpecularIor() == 1.5f &&
              material.getDiffuseRoughness() == 0.f,
              "The OpenPBR defaults are the legacy look: no opt-in, F0 0.04, Lambert.");
      // A default-constructed material has not hashed yet; an unrelated setter computes its key.
      material.setAnisotropyConstant(material.getAnisotropyConstant());
      const XXH64_hash_t base = material.getHash();

      // Setting a default explicitly keeps the key.
      material.setBsdfModel(0);
      material.setSpecularWeight(1.f);
      material.setSpecularColor(Vector3(1.f));
      material.setSpecularIor(1.5f);
      material.setDiffuseRoughness(0.f);
      require(material.getHash() == base, "Explicit defaults must not change a material's key.");

      material.setBsdfModel(1);
      require(material.getHash() != base, "Opting in must change the key.");
      material.setBsdfModel(0);
      require(material.getHash() == base, "Going back to the default must restore the key.");

      material.setSpecularIor(1.8f);
      require(material.getHash() != base, "A non-default IOR must change the key.");
      material.setSpecularIor(1.5f);
      material.setDiffuseRoughness(0.5f);
      require(material.getHash() != base, "A non-default diffuse roughness must change the key.");
      material.setDiffuseRoughness(0.f);
      require(material.getHash() == base, "Back at the defaults the key is the original one.");

      // The inputs are sanitized into their ranges.
      material.setSpecularIor(0.5f);
      require(material.getSpecularIor() == 1.f, "The IOR is clamped to at least 1.");
      material.setBsdfModel(7);
      require(material.getBsdfModel() == 1, "bsdf_model is clamped to 0 or 1.");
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
      require(offset == kSurfaceMaterialGPUSize, "An extension entry stays 64 bytes.");
      return bytes;
    }

    // The BSDF entry carries the opt-in (B flag bit 12) and the diffuse roughness (low byte of B word 31). The material's
    // own entry only gains the pointer to it (SURFACE_MATERIAL_EXTENSION_FLAG_BSDF_ENTRY).
    void testBsdfEntry() {
      const RtSubsurfaceMaterial plain = makeEntry();
      RtSubsurfaceMaterial openPbr = makeEntry();
      openPbr.setOpenPbr(0.5f);

      require(!plain.hasBsdfEntry(), "A plain entry has no BSDF entry.");
      require(openPbr.hasBsdfEntry(), "OpenPBR inputs need the BSDF entry.");

      const auto& words = openPbr.getBsdfWords();
      require(words[0] == SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR, "Only the OpenPBR flag is set in B word 0.");
      require(words[SURFACE_MATERIAL_BSDF_ENTRY_OPEN_PBR_WORD] == 128,
              "Diffuse roughness 0.5 is stored as 128 in the low byte of B word 31.");
      for (std::size_t w = 1; w < words.size(); ++w) {
        if (w != SURFACE_MATERIAL_BSDF_ENTRY_OPEN_PBR_WORD) {
          require(words[w] == 0, "The other B words stay 0.");
        }
      }

      // The GPU copy of B holds the words as they are.
      const auto bBytes = gpuBytes(openPbr.bsdfEntry());
      uint16_t word31 = 0;
      std::memcpy(&word31, bBytes.data() + SURFACE_MATERIAL_BSDF_ENTRY_OPEN_PBR_WORD * 2, sizeof(word31));
      require(word31 == 128, "B word 31 reaches the GPU.");

      // A's GPU words differ from the plain entry's in the B pointer only.
      const auto plainBytes = gpuBytes(plain);
      const auto openPbrBytes = gpuBytes(openPbr);
      uint16_t plainFlags = 0, openPbrFlags = 0;
      std::memcpy(&plainFlags, plainBytes.data(), 2);
      std::memcpy(&openPbrFlags, openPbrBytes.data(), 2);
      require((plainFlags ^ openPbrFlags) == SURFACE_MATERIAL_EXTENSION_FLAG_BSDF_ENTRY,
              "Entry A gains only the BSDF entry flag.");
      require(std::memcmp(plainBytes.data() + 2, openPbrBytes.data() + 2, kSurfaceMaterialGPUSize - 2) == 0,
              "Entry A's other words do not change.");
      require(plain.getHash() != openPbr.getHash(), "The entry cache must keep OpenPBR entries apart.");

      RtSubsurfaceMaterial lambert = makeEntry();
      lambert.setOpenPbr(0.f);
      require(lambert.hasBsdfEntry(), "An opt-in with diffuse roughness 0 still has the BSDF entry.");
      require(lambert.getHash() != plain.getHash() && lambert.getHash() != openPbr.getHash(),
              "An opt-in with diffuse roughness 0 is still an opt-in.");

      static_assert((SURFACE_MATERIAL_BSDF_ENTRY_FLAG_OPEN_PBR &
                     (SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_DIELECTRIC_SPECULAR_DIRECT_ONLY |
                      SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION)) == 0,
                    "The OpenPBR B flag must be free.");
      static_assert(SURFACE_MATERIAL_BSDF_ENTRY_OPEN_PBR_WORD != SURFACE_MATERIAL_BSDF_ENTRY_SPECULAR_OCCLUSION_WORD,
                    "Word 31 is not the specular occlusion word.");
    }

    // The interaction flag survives the G-buffer and does not collide with the other interaction flags.
    void testInteractionFlag() {
      static_assert((OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_OPEN_PBR & OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_MASK) ==
                    OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_OPEN_PBR, "The opt-in must survive the G-buffer flag mask.");
      static_assert((OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_OPEN_PBR &
                     (OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_HEIGHT_TEXTURE |
                      OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_USE_THIN_FILM_LAYER |
                      OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_USE_LEGACY_DEFAULTS |
                      OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_DIRECT_ONLY_SPECULAR |
                      OPAQUE_SURFACE_MATERIAL_INTERACTION_FLAG_HAS_CLEAR_COAT)) == 0,
                    "The opt-in bit must be free.");
    }

    // The F0 fold of rtx_scene_manager.cpp: weight * colour * ((ior - 1) / (ior + 1))^2.
    void testSpecularFold() {
      const auto f0 = [](float ior) { const float r = (ior - 1.f) / (ior + 1.f); return r * r; };
      require(std::abs(f0(1.5f) - 0.04f) < 1e-6f, "IOR 1.5 gives the standard F0 of 0.04.");
      require(std::abs(f0(1.f)) < 1e-9f, "IOR 1 reflects nothing.");
      require(f0(3.f) == 0.25f, "IOR 3 gives F0 0.25.");
    }
  }
}

int main() {
  try {
    dxvk::testKeyNeutralDefaults();
    dxvk::testBsdfEntry();
    dxvk::testInteractionFlag();
    dxvk::testSpecularFold();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
