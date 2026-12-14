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
#include <cstddef>
#include <cstring>
#include <memory>
#include <vector>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"
#include "../../../src/dxvk/rtx_render/rtx_sparse_unique_cache.h"

// The terrain layers entries of a surface material extension (documentation/SurfaceMaterialExtension.md, "Entry T"):
// the flag on entry A, the order of the entries after it, their words and the hash.
namespace dxvk {
  Logger Logger::s_instance("test_terrain_layers_entry.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    RtSubsurfaceMaterial makeEntry() {
      return RtSubsurfaceMaterial {
        kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex, kSurfaceMaterialInvalidTextureIndex,
        Vector3(0.f), 0.f, Vector3(0.f), 0.f, 0.f, 0.f, false };
    }

    std::shared_ptr<RtTerrainLayersEntries> makeTerrain(bool heights) {
      auto terrain = std::make_shared<RtTerrainLayersEntries>();
      terrain->words.fill(0);
      terrain->heightWords.fill(0);
      for (uint32_t i = RtTerrainLayersEntries::kAlbedoTextureIndices; i <= RtTerrainLayersEntries::kTintTextureIndex; ++i) {
        terrain->words[i] = uint16_t(kSurfaceMaterialInvalidTextureIndex);
      }
      terrain->words[RtTerrainLayersEntries::kLayerCount] = 2;
      terrain->words[RtTerrainLayersEntries::kAlbedoTextureIndices + 0] = 10;
      terrain->words[RtTerrainLayersEntries::kAlbedoTextureIndices + 1] = 11;
      terrain->words[RtTerrainLayersEntries::kNormalTextureIndices + 0] = 12;
      terrain->words[RtTerrainLayersEntries::kWeightTextureIndices + 0] = 13;
      for (uint32_t i = 0; i < TERRAIN_LAYERS_MATERIAL_MAX_LAYERS; ++i) {
        terrain->heightWords[RtTerrainLayersEntries::kHeightTextureIndices + i] = uint16_t(kSurfaceMaterialInvalidTextureIndex);
      }
      if (heights) {
        terrain->words[RtTerrainLayersEntries::kFlags] |= TERRAIN_LAYERS_MATERIAL_FLAG_HEIGHTS;
        terrain->heightWords[RtTerrainLayersEntries::kHeightLayerMask] = 1;
        terrain->heightWords[RtTerrainLayersEntries::kHeightTextureIndices + 0] = 14;
      }
      return terrain;
    }

    uint16_t gpuWord0(const RtSubsurfaceMaterial& entry) {
      std::array<unsigned char, kSurfaceMaterialGPUSize> bytes {};
      std::size_t offset = 0;
      entry.writeGPUData(bytes.data(), offset);
      require(offset == kSurfaceMaterialGPUSize, "Every entry is one 64-byte record.");
      uint16_t word = 0;
      std::memcpy(&word, bytes.data(), sizeof(word));
      return word;
    }

    void testFlagAndOrder() {
      static_assert((SURFACE_MATERIAL_EXTENSION_FLAG_TERRAIN_LAYERS & SURFACE_MATERIAL_EXTENSION_FLAG_BSDF_ENTRY) == 0,
                    "The terrain layers flag must be free.");
      static_assert(sizeof(RtTerrainLayersEntries::words) == kSurfaceMaterialGPUSize, "Entry T is one record.");

      RtSubsurfaceMaterial plain = makeEntry();
      require(!plain.hasTerrainLayers() && plain.successorEntries().empty(), "An entry without layers has no successors.");
      require((gpuWord0(plain) & SURFACE_MATERIAL_EXTENSION_FLAG_TERRAIN_LAYERS) == 0, "Without layers the flag is clear.");

      RtSubsurfaceMaterial terrain = makeEntry();
      terrain.setTerrainLayers(makeTerrain(false));
      require((gpuWord0(terrain) & SURFACE_MATERIAL_EXTENSION_FLAG_TERRAIN_LAYERS) != 0, "Entry A carries the flag.");
      require((gpuWord0(terrain) & SURFACE_MATERIAL_EXTENSION_FLAG_BSDF_ENTRY) == 0, "No BSDF entry was asked for.");
      auto successors = terrain.successorEntries();
      require(successors.size() == 1 && successors[0].isRawEntry(), "Entry T alone follows A.");
      require(gpuWord0(successors[0]) == 0, "Entry T's word 0 holds its own flags.");

      RtSubsurfaceMaterial both = makeEntry();
      both.setOpenPbr(0.5f);
      both.setTerrainLayers(makeTerrain(true));
      successors = both.successorEntries();
      require(successors.size() == 3, "B, T and the height entry follow A.");
      require(gpuWord0(successors[0]) == both.getBsdfWords()[0], "B comes first.");
      require(gpuWord0(successors[1]) == TERRAIN_LAYERS_MATERIAL_FLAG_HEIGHTS, "Then entry T.");
      require(gpuWord0(successors[2]) == 1, "Then the height entry, its layer mask in word 0.");

      // The textures of T and its height entry are reported by A, once each.
      std::vector<uint32_t> reported;
      both.forEachTextureIndex([&](uint32_t index) {
        if (index != kSurfaceMaterialInvalidTextureIndex) {
          reported.push_back(index);
        }
      });
      require(reported == std::vector<uint32_t>({ 10, 11, 12, 13, 14 }), "A reports the layer textures.");
      successors[1].forEachTextureIndex([&](uint32_t) { require(false, "Entry T itself reports no texture."); });
    }

    void testHash() {
      RtSubsurfaceMaterial plain = makeEntry();
      RtSubsurfaceMaterial a = makeEntry();
      a.setTerrainLayers(makeTerrain(false));
      RtSubsurfaceMaterial b = makeEntry();
      b.setTerrainLayers(makeTerrain(false));
      RtSubsurfaceMaterial c = makeEntry();
      c.setTerrainLayers(makeTerrain(true));
      require(a.getHash() != plain.getHash(), "The layers change the hash.");
      require(a.getHash() == b.getHash(), "Equal layers hash alike.");
      require(a.getHash() != c.getHash(), "The height entry is hashed too.");
      require(a.successorEntries()[0].getHash() != a.getHash(), "Entry T hashes apart from A.");
    }

    // trackWithSuccessors keeps the run together and stores it once.
    void testCacheRun() {
      struct HashFn {
        size_t operator()(const RtSurfaceMaterial& m) const {
          return m.getHash();
        }
      };
      SparseUniqueCache<RtSurfaceMaterial, HashFn> cache;
      RtSubsurfaceMaterial entry = makeEntry();
      entry.setTerrainLayers(makeTerrain(true));
      std::vector<RtSurfaceMaterial> successors;
      for (const RtSubsurfaceMaterial& successor : entry.successorEntries()) {
        successors.emplace_back(successor);
      }
      const uint32_t first = cache.trackWithSuccessors(RtSurfaceMaterial { entry }, successors);
      const uint32_t again = cache.trackWithSuccessors(RtSurfaceMaterial { entry }, successors);
      require(first == again, "The same entry is stored once.");
      require(cache.getObjectTable().size() == 3, "A, T and the height entry are stored in a row.");
      require(cache.getObjectTable()[first + 1].getSubsurfaceMaterial().isRawEntry(), "T follows A.");
    }
  }
}

int main() {
  try {
    dxvk::testFlagAndOrder();
    dxvk::testHash();
    dxvk::testCacheRun();
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
