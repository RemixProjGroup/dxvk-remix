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

#include <remix/remix_c.h>

#include <cstdint>
#include <vector>

// Material descriptions of the Remix API (remixapi_MaterialInfoMappingEXT, docs/RemixApi.md, "Material descriptions").
// A mapping becomes a plan on the calling thread: the texture each material input reads, and the textures to make for
// the inputs that the material cannot read as they are. The command stream runs the plan before the material is made,
// so the material names the made textures by hash, as it names any API texture.
namespace dxvk {
  class DxvkContext;
  class DxvkDevice;

  namespace remix_material {

    // The material inputs that a mapping can give a texture.
    enum Output : uint32_t {
      kAlbedo,
      kNormal,
      kRoughness,
      kMetallic,
      kEmissive,
      kHeight,
      kOutputCount
    };

    // A texture made for one input, or with alias set, a second name for sources[0] under its own encoding.
    struct Prep {
      uint32_t output = kAlbedo;
      // The hash that the material names the texture by.
      uint64_t key = 0;
      uint64_t sources[2] = {};
      uint64_t palette = 0;
      // MATERIAL_TEXTURE_PREP_* channel descriptions of R, G, B and A.
      uint32_t channels[4] = {};
      float scales[4] = { 1.f, 1.f, 1.f, 1.f };
      float biases[4] = {};
      float tint[3] = { 1.f, 1.f, 1.f };
      float floorValue = 0.f;
      float paletteRow = 0.f;
      // remixapi_MaterialInfoMappingAlbedoEXT's palette lookup. The defaults are the lookup of the mapping alone.
      float paletteGamma = 1.f;
      float paletteShade = 0.f;
      // remixapi_MaterialInfoMappingAlbedoEXT's palette bands (revision 2). 0 or 1 is one row.
      uint32_t paletteBands = 0;
      float paletteRowEnd = 0.f;
      // MATERIAL_TEXTURE_PREP_USE_PALETTE, _USE_FLOOR and the palette input bits.
      uint32_t flags = 0;
      bool alias = false;
      // The caller gave the key (remixapi_MaterialInfoMappingAlbedoEXT::madeHash), so other materials may share the texture.
      bool sharedKey = false;
      // The HostTextureEncoding of the texture, or kSourceEncoding for the encoding of sources[0].
      uint8_t encoding = 0;
    };
    constexpr uint8_t kSourceEncoding = 0xFF;

    struct Plan {
      // The hash of the texture each input reads, 0 for the material's own field.
      uint64_t textures[kOutputCount] = {};
      std::vector<Prep> preps;
      // Multiplies the material's albedo tint (remixapi_MaterialInfoOpaqueAlbedoTintEXT).
      float albedoTint[3] = { 1.f, 1.f, 1.f };
      uint32_t vertexColor = REMIXAPI_VERTEX_COLOR_IGNORE;
    };

    // Returns the mapping chained from pNext, or null.
    const remixapi_MaterialInfoMappingEXT* findMapping(const void* pNext);

    // Returns the made albedo's description chained from pNext, or null.
    const remixapi_MaterialInfoMappingAlbedoEXT* findMappingAlbedo(const void* pNext);
    // Returns the chain's remixapi_MaterialInfoDielectricSpecularEXT.
    // Returns nullptr when there is none or its body is too small for revision 1.
    const remixapi_MaterialInfoDielectricSpecularEXT* findDielectricSpecular(const void* pNext);
    // Returns the chain's remixapi_MaterialInfoSpecularOcclusionEXT.
    // Returns nullptr when there is none or its body is too small for revision 1.
    const remixapi_MaterialInfoSpecularOcclusionEXT* findSpecularOcclusion(const void* pNext);

    // Returns the revision 2 occlusionTexture hash of a specular occlusion struct, or 0 for revision 1 or null.
    uint64_t getSpecularOcclusionTextureHash(const remixapi_MaterialInfoSpecularOcclusionEXT* ext);

    // Returns the chain's remixapi_MaterialInfoOpenPbrEXT, or nullptr when it has none or its body is too small.
    const remixapi_MaterialInfoOpenPbrEXT* findOpenPbr(const void* pNext);

    // Checks a mapping, and the description of its made albedo when there is one (null otherwise), and makes its plan.
    // material is the material's hash, which keys the textures it makes unless the albedo description gives a key.
    // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a mapping that cannot be read.
    remixapi_ErrorCode makePlan(const remixapi_MaterialInfoMappingEXT& mapping, const remixapi_MaterialInfoMappingAlbedoEXT* albedo,
                                uint64_t material, Plan& out);

    // Command stream: drops the textures that the material made before, then makes and registers the plan's textures.
    void runPlan(DxvkContext& ctx, uint64_t material, const Plan& plan);

    // Command stream: drops the textures that the material made.
    void releaseMaterial(DxvkContext& ctx, uint64_t material);

    // QueryFormatSupport with REMIXAPI_FORMAT_USE_TEXTURE: the shared table, and the device's answer when there is a
    // device. A format that the two disagree on is logged once.
    bool textureFormatSupported(DxvkDevice* device, uint32_t format);

    // Shutdown: forgets the made textures. The textures themselves go with their materials.
    void clear();
  }
}
