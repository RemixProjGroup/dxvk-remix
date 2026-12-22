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
#include "rtx_remix_api_material.h"

#include "rtx_context.h"
#include "rtx_fork_hooks.h"
#include "rtx_shader_manager.h"
#include "rtx_texture.h"
#include "rtx_texture_manager.h"

#include "../dxvk_device.h"
#include "../dxvk_image.h"
#include "../dxvk_objects.h"
#include "../dxvk_util.h"

#include "../../util/log/log.h"
#include "../../util/util_once.h"
#include "../../util/util_remix_api_discovery.h"
#include "../../util/util_string.h"
#include "../../util/xxHash/xxhash.h"

#include "rtx/pass/image_utils/material_texture_prep.h"
#include <rtx_shaders/material_texture_prep.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

namespace dxvk {
  namespace {
    using remix_material::Plan;
    using remix_material::Prep;

    class MaterialTexturePrepShader : public ManagedShader {
      SHADER_SOURCE(MaterialTexturePrepShader, VK_SHADER_STAGE_COMPUTE_BIT, material_texture_prep)

      PUSH_CONSTANTS(MaterialTexturePrepArgs)

      BEGIN_PARAMETER()
        RW_TEXTURE2D(MATERIAL_TEXTURE_PREP_OUTPUT)
        SAMPLER2D(MATERIAL_TEXTURE_PREP_SOURCE0)
        SAMPLER2D(MATERIAL_TEXTURE_PREP_SOURCE1)
        SAMPLER2D(MATERIAL_TEXTURE_PREP_PALETTE)
      END_PARAMETER()
    };

    PREWARM_SHADER_PIPELINE(MaterialTexturePrepShader);

    static_assert(sizeof(remixapi_TextureSlot) == 32, "A slot keeps the 8-byte alignment of the slots after it");
    static_assert(sizeof(remixapi_MaterialInfoMappingEXT) - offsetof(remixapi_MaterialInfoMappingEXT, bodySize) == 272,
                  "The body of a flat struct is the same on x86 and x64");
    static_assert(sizeof(remixapi_MaterialInfoMappingAlbedoEXT) - offsetof(remixapi_MaterialInfoMappingAlbedoEXT, bodySize) == 40,
                  "The body of a flat struct is the same on x86 and x64");
    static_assert(sizeof(MaterialTexturePrepArgs) == 112, "The push constants hold scalars only");
    // The body of revision 1 of remixapi_MaterialInfoMappingAlbedoEXT, without the palette bands.
    constexpr uint32_t kAlbedoBodyRevision1 = 32;
    static_assert(sizeof(remixapi_MaterialInfoDielectricSpecularEXT) - offsetof(remixapi_MaterialInfoDielectricSpecularEXT, bodySize) == 24,
                  "The body of a flat struct is the same on x86 and x64");
    // The body of revision 1 of remixapi_MaterialInfoSpecularOcclusionEXT, without occlusionTexture.
    constexpr uint32_t kSpecularOcclusionBodyRevision1 = 24;
    static_assert(offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, occlusionTexture) -
                  offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, bodySize) == kSpecularOcclusionBodyRevision1,
                  "Revision 1 body size of remixapi_MaterialInfoSpecularOcclusionEXT must remain 24");
    static_assert(sizeof(remixapi_MaterialInfoSpecularOcclusionEXT) - offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, bodySize) == 32,
                  "The body of a flat struct is the same on x86 and x64");
    static_assert(sizeof(remixapi_MaterialInfoOpenPbrEXT) - offsetof(remixapi_MaterialInfoOpenPbrEXT, bodySize) == 104,
                  "The body of a flat struct is the same on x86 and x64");

    // The textures each material made, by material hash, and how many materials hold each made texture. A texture
    // under a key that the caller gave may be held by several materials. The command stream fills both, and Shutdown
    // clears them.
    std::mutex s_madeMutex;
    std::unordered_map<uint64_t, std::vector<uint64_t>> s_madeTextures;
    std::unordered_map<uint64_t, uint32_t> s_madeHolders;

    constexpr uint32_t kKnownSlotFlags = REMIXAPI_TEXTURE_SLOT_FLAG_INVERT | REMIXAPI_TEXTURE_SLOT_FLAG_SRGB;
    constexpr uint32_t kKnownPaletteFlags = REMIXAPI_PALETTE_FLAG_INPUT_SRGB | REMIXAPI_PALETTE_FLAG_LINEAR;

    bool isFiniteValue(float value) {
      return std::isfinite(value);
    }

    float slotScale(const remixapi_TextureSlot& slot) {
      return slot.scale == 0.f ? 1.f : slot.scale;
    }

    // The slot reads its texture's values unchanged: no scale, bias or flag.
    bool unchanged(const remixapi_TextureSlot& slot) {
      return slotScale(slot) == 1.f && slot.bias == 0.f && slot.flags == 0;
    }

    // The checks every slot passes.
    bool slotReadable(const remixapi_TextureSlot& slot) {
      return slot.channel <= REMIXAPI_TEXTURE_CHANNEL_LUMINANCE && (slot.flags & ~kKnownSlotFlags) == 0 &&
             slot.texcoordSet == 0 && isFiniteValue(slot.scale) && isFiniteValue(slot.bias);
    }

    // The channel description of a scalar read of the slot from the source.
    uint32_t scalarChannel(const remixapi_TextureSlot& slot, uint32_t from) {
      uint32_t desc = from | (slot.channel << MATERIAL_TEXTURE_PREP_CHANNEL_SHIFT);
      desc |= (slot.flags & REMIXAPI_TEXTURE_SLOT_FLAG_INVERT) != 0 ? MATERIAL_TEXTURE_PREP_INVERT : 0u;
      desc |= (slot.flags & REMIXAPI_TEXTURE_SLOT_FLAG_SRGB) != 0 ? MATERIAL_TEXTURE_PREP_LINEARIZE : 0u;
      return desc;
    }

    // The channel description of a color slot's channel (R, G or B) from source 0.
    uint32_t colorChannel(const remixapi_TextureSlot& slot, uint32_t channel) {
      uint32_t desc = MATERIAL_TEXTURE_PREP_FROM_SOURCE0 | (channel << MATERIAL_TEXTURE_PREP_CHANNEL_SHIFT);
      desc |= (slot.flags & REMIXAPI_TEXTURE_SLOT_FLAG_INVERT) != 0 ? MATERIAL_TEXTURE_PREP_INVERT : 0u;
      return desc;
    }

    // A texture's hash for the prep, from the material, the input and everything that the prep reads.
    uint64_t prepKey(uint64_t material, const Prep& prep) {
      XXH64_hash_t key = XXH64(&prep.output, sizeof(prep.output), material);
      key = XXH64(prep.sources, sizeof(prep.sources), key);
      key = XXH64(&prep.palette, sizeof(prep.palette), key);
      key = XXH64(prep.channels, sizeof(prep.channels), key);
      key = XXH64(prep.scales, sizeof(prep.scales), key);
      key = XXH64(prep.biases, sizeof(prep.biases), key);
      key = XXH64(prep.tint, sizeof(prep.tint), key);
      key = XXH64(&prep.floorValue, sizeof(prep.floorValue), key);
      key = XXH64(&prep.paletteRow, sizeof(prep.paletteRow), key);
      // Folded only when set, so the keys of mappings without a palette lookup stay as they are.
      if (prep.paletteGamma != 1.f || prep.paletteShade != 0.f) {
        key = XXH64(&prep.paletteGamma, sizeof(prep.paletteGamma), key);
        key = XXH64(&prep.paletteShade, sizeof(prep.paletteShade), key);
      }
      // Folded only when set, so the keys of mappings without palette bands stay as they are.
      if (prep.paletteBands > 1) {
        key = XXH64(&prep.paletteBands, sizeof(prep.paletteBands), key);
        key = XXH64(&prep.paletteRowEnd, sizeof(prep.paletteRowEnd), key);
      }
      key = XXH64(&prep.flags, sizeof(prep.flags), key);
      const uint32_t aliasAndEncoding = (prep.alias ? 0x100u : 0u) | prep.encoding;
      key = XXH64(&aliasAndEncoding, sizeof(aliasAndEncoding), key);
      return key != 0 ? key : 1;
    }

    // A prep whose key the caller gave keeps it.
    void addPrep(uint64_t material, Prep&& prep, Plan& out) {
      if (!prep.sharedKey) {
        prep.key = prepKey(material, prep);
      }
      out.textures[prep.output] = prep.key;
      out.preps.push_back(std::move(prep));
    }

    // A color input (albedo without its alpha, or emissive) read from source 0 with the slot's scale and bias.
    void colorChannels(const remixapi_TextureSlot& slot, Prep& prep) {
      for (uint32_t c = 0; c < 3; ++c) {
        prep.channels[c] = colorChannel(slot, c);
        prep.scales[c] = slotScale(slot);
        prep.biases[c] = slot.bias;
      }
    }

    // A scalar input in R, G and B, with A at 1.
    Prep scalarPrep(uint32_t output, const remixapi_TextureSlot& slot) {
      Prep prep;
      prep.output = output;
      prep.sources[0] = slot.texture;
      for (uint32_t c = 0; c < 3; ++c) {
        prep.channels[c] = scalarChannel(slot, MATERIAL_TEXTURE_PREP_FROM_SOURCE0);
        prep.scales[c] = slotScale(slot);
        prep.biases[c] = slot.bias;
      }
      prep.channels[3] = MATERIAL_TEXTURE_PREP_FROM_ONE;
      return prep;
    }

    // A scalar slot: its texture as it is when it reads R unchanged, a made texture otherwise.
    bool planScalar(uint64_t material, uint32_t output, const remixapi_TextureSlot& slot, Plan& out) {
      if (slot.encoding != REMIXAPI_TEXTURE_ENCODING_NONE) {
        return false;
      }
      const bool asItIs = slot.channel == REMIXAPI_TEXTURE_CHANNEL_R && unchanged(slot);
      if (slot.texture == 0) {
        return asItIs;
      }
      if (asItIs) {
        out.textures[output] = slot.texture;
        return true;
      }
      addPrep(material, scalarPrep(output, slot), out);
      return true;
    }

    // Finds an API texture by hash, as a material's "0x" path does.
    bool findTexture(DxvkContext& ctx, uint64_t hash, TextureRef& out) {
      if (hash == 0) {
        return false;
      }
      char path[32];
      std::snprintf(path, sizeof(path), "0x%016llx", static_cast<unsigned long long>(hash));
      TextureRef found;
      if (!fork_hooks::textureHashPathLookup(ctx, std::filesystem::path(path), found) || found.getImageView() == nullptr) {
        return false;
      }
      out = found;
      return true;
    }

    // The mip of a source that matches the output's mip in size.
    float sourceLod(const DxvkImageView& source, const VkExtent3D& outputBase, uint32_t mip) {
      const VkExtent3D sourceBase = source.mipLevelExtent(0);
      const float ratio = float(std::max(sourceBase.width, 1u)) / float(std::max(outputBase.width, 1u));
      const float lod = float(mip) + std::log2(ratio);
      return std::clamp(lod, 0.f, float(source.info().numLevels - 1));
    }

    // Makes the prep's texture with the mips of source 0, and returns a view of all of them, or null.
    Rc<DxvkImageView> makeTexture(DxvkContext& ctx, const Prep& prep, DxvkImageView* source0, DxvkImageView* source1,
                                  DxvkImageView* palette) {
      const VkExtent3D base = source0->mipLevelExtent(0);
      const uint32_t mips = std::max(source0->info().numLevels, 1u);
      // Palette bands stack copies of the albedo along V, one palette row each.
      const uint32_t bands = std::max(prep.paletteBands, 1u);

      DxvkImageCreateInfo imageInfo = {};
      imageInfo.type        = VK_IMAGE_TYPE_2D;
      imageInfo.format      = VK_FORMAT_R8G8B8A8_UNORM;
      imageInfo.flags       = 0;
      imageInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
      imageInfo.extent      = { base.width, base.height * bands, 1u };
      imageInfo.numLayers   = 1;
      imageInfo.mipLevels   = mips;
      imageInfo.usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
      imageInfo.stages      = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                              VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
      imageInfo.access      = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      imageInfo.tiling      = VK_IMAGE_TILING_OPTIMAL;
      imageInfo.layout      = VK_IMAGE_LAYOUT_UNDEFINED;
      Rc<DxvkImage> image = ctx.getDevice()->createImage(imageInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                         DxvkMemoryStats::Category::RTXMaterialTexture,
                                                         "Remix API material texture");
      if (image == nullptr) {
        return nullptr;
      }
      ctx.changeImageLayout(image, VK_IMAGE_LAYOUT_GENERAL);

      DxvkImageViewCreateInfo viewInfo = {};
      viewInfo.type      = VK_IMAGE_VIEW_TYPE_2D;
      viewInfo.format    = VK_FORMAT_R8G8B8A8_UNORM;
      viewInfo.usage     = VK_IMAGE_USAGE_STORAGE_BIT;
      viewInfo.aspect    = VK_IMAGE_ASPECT_COLOR_BIT;
      viewInfo.minLayer  = 0;
      viewInfo.numLayers = 1;
      viewInfo.numLevels = 1;

      const Rc<DxvkImageView> view0 = Rc<DxvkImageView>(source0);
      const Rc<DxvkImageView> view1 = Rc<DxvkImageView>(source1 != nullptr ? source1 : source0);
      const Rc<DxvkImageView> paletteView = Rc<DxvkImageView>(palette != nullptr ? palette : source0);
      Resources& resources = ctx.getCommonObjects()->getResources();
      const Rc<DxvkSampler> nearest = resources.getSampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                                           VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
      const Rc<DxvkSampler> linear = resources.getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                                          VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

      MaterialTexturePrepArgs args = {};
      args.channel0 = prep.channels[0];
      args.channel1 = prep.channels[1];
      args.channel2 = prep.channels[2];
      args.channel3 = prep.channels[3];
      args.scale0 = prep.scales[0];
      args.scale1 = prep.scales[1];
      args.scale2 = prep.scales[2];
      args.scale3 = prep.scales[3];
      args.bias0 = prep.biases[0];
      args.bias1 = prep.biases[1];
      args.bias2 = prep.biases[2];
      args.bias3 = prep.biases[3];
      args.tintR = prep.tint[0];
      args.tintG = prep.tint[1];
      args.tintB = prep.tint[2];
      args.paletteRow = prep.paletteRow;
      args.floorValue = prep.floorValue;
      args.paletteGamma = prep.paletteGamma;
      args.paletteShade = prep.paletteShade;
      args.paletteBands = bands;
      args.paletteRowEnd = prep.paletteRowEnd;
      args.flags = prep.flags;
      args.flags |= TextureUtils::isSRGB(view0->info().format) ? MATERIAL_TEXTURE_PREP_SOURCE0_SRGB : 0u;
      args.flags |= TextureUtils::isSRGB(view1->info().format) ? MATERIAL_TEXTURE_PREP_SOURCE1_SRGB : 0u;
      args.flags |= TextureUtils::isSRGB(paletteView->info().format) ? MATERIAL_TEXTURE_PREP_PALETTE_SRGB : 0u;

      for (uint32_t mip = 0; mip < mips; ++mip) {
        viewInfo.minLevel = mip;
        const Rc<DxvkImageView> mipView = ctx.getDevice()->createImageView(image, viewInfo);
        const VkExtent3D extent = image->mipLevelExtent(mip);
        args.extent = uvec2 { extent.width, extent.height };
        args.lod0 = float(mip);
        args.lod1 = sourceLod(*view1, base, mip);

        ctx.setPushConstantBank(DxvkPushConstantBank::RTX);
        ctx.pushConstants(0, sizeof(args), &args);
        ctx.bindResourceView(MATERIAL_TEXTURE_PREP_OUTPUT, mipView, nullptr);
        ctx.bindResourceView(MATERIAL_TEXTURE_PREP_SOURCE0, view0, nullptr);
        ctx.bindResourceSampler(MATERIAL_TEXTURE_PREP_SOURCE0, nearest);
        ctx.bindResourceView(MATERIAL_TEXTURE_PREP_SOURCE1, view1, nullptr);
        ctx.bindResourceSampler(MATERIAL_TEXTURE_PREP_SOURCE1, nearest);
        ctx.bindResourceView(MATERIAL_TEXTURE_PREP_PALETTE, paletteView, nullptr);
        ctx.bindResourceSampler(MATERIAL_TEXTURE_PREP_PALETTE, linear);
        ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, MaterialTexturePrepShader::getShader());
        const VkExtent3D groups = util::computeBlockCount(VkExtent3D { extent.width, extent.height, 1u },
                                                          VkExtent3D { 16, 16, 1 });
        ctx.dispatch(groups.width, groups.height, groups.depth);
      }

      DxvkImageViewCreateInfo sampledInfo = viewInfo;
      sampledInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
      sampledInfo.minLevel = 0;
      sampledInfo.numLevels = mips;
      return ctx.getDevice()->createImageView(image, sampledInfo);
    }
  }

  namespace remix_material {

    const remixapi_MaterialInfoMappingEXT* findMapping(const void* pNext) {
      struct Header { remixapi_StructType sType; void* pNext; };
      uint32_t walked = 0;
      for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
           h = static_cast<const Header*>(h->pNext), ++walked) {
        if (h->sType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT) {
          return reinterpret_cast<const remixapi_MaterialInfoMappingEXT*>(h);
        }
        if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
          break;
        }
      }
      return nullptr;
    }

    const remixapi_MaterialInfoMappingAlbedoEXT* findMappingAlbedo(const void* pNext) {
      struct Header { remixapi_StructType sType; void* pNext; };
      uint32_t walked = 0;
      for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
           h = static_cast<const Header*>(h->pNext), ++walked) {
        if (h->sType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT) {
          return reinterpret_cast<const remixapi_MaterialInfoMappingAlbedoEXT*>(h);
        }
        if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
          break;
        }
      }
      return nullptr;
    }

    const remixapi_MaterialInfoDielectricSpecularEXT* findDielectricSpecular(const void* pNext) {
      struct Header { remixapi_StructType sType; void* pNext; };
      uint32_t walked = 0;
      for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
           h = static_cast<const Header*>(h->pNext), ++walked) {
        if (h->sType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT) {
          const auto* ext = reinterpret_cast<const remixapi_MaterialInfoDielectricSpecularEXT*>(h);
          constexpr uint32_t kBody = uint32_t(sizeof(remixapi_MaterialInfoDielectricSpecularEXT) -
                                              offsetof(remixapi_MaterialInfoDielectricSpecularEXT, bodySize));
          return ext->bodySize >= kBody && ext->revision >= 1 ? ext : nullptr;
        }
        if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
          break;
        }
      }
      return nullptr;
    }

    const remixapi_MaterialInfoSpecularOcclusionEXT* findSpecularOcclusion(const void* pNext) {
      struct Header { remixapi_StructType sType; void* pNext; };
      uint32_t walked = 0;
      for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
           h = static_cast<const Header*>(h->pNext), ++walked) {
        if (h->sType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT) {
          const auto* ext = reinterpret_cast<const remixapi_MaterialInfoSpecularOcclusionEXT*>(h);
          return ext->bodySize >= kSpecularOcclusionBodyRevision1 && ext->revision >= 1 ? ext : nullptr;
        }
        if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
          break;
        }
      }
      return nullptr;
    }

    uint64_t getSpecularOcclusionTextureHash(const remixapi_MaterialInfoSpecularOcclusionEXT* ext) {
      constexpr uint32_t kBodyRev2 = uint32_t(sizeof(remixapi_MaterialInfoSpecularOcclusionEXT) -
                                              offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, bodySize));
      if (ext == nullptr || ext->revision < 2 || ext->bodySize < kBodyRev2) {
        return 0;
      }
      return ext->occlusionTexture;
    }

    const remixapi_MaterialInfoOpenPbrEXT* findOpenPbr(const void* pNext) {
      struct Header { remixapi_StructType sType; void* pNext; };
      uint32_t walked = 0;
      for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
           h = static_cast<const Header*>(h->pNext), ++walked) {
        if (h->sType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT) {
          const auto* ext = reinterpret_cast<const remixapi_MaterialInfoOpenPbrEXT*>(h);
          constexpr uint32_t kBody = uint32_t(sizeof(remixapi_MaterialInfoOpenPbrEXT) -
                                              offsetof(remixapi_MaterialInfoOpenPbrEXT, bodySize));
          return ext->bodySize >= kBody && ext->revision >= 1 ? ext : nullptr;
        }
        if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
          break;
        }
      }
      return nullptr;
    }

    remixapi_ErrorCode makePlan(const remixapi_MaterialInfoMappingEXT& mapping, const remixapi_MaterialInfoMappingAlbedoEXT* albedoInfo,
                                uint64_t material, Plan& out) {
      constexpr uint32_t kBody = uint32_t(sizeof(remixapi_MaterialInfoMappingEXT) -
                                          offsetof(remixapi_MaterialInfoMappingEXT, bodySize));
      constexpr uint32_t kAlbedoBody = uint32_t(sizeof(remixapi_MaterialInfoMappingAlbedoEXT) -
                                                offsetof(remixapi_MaterialInfoMappingAlbedoEXT, bodySize));
      out = Plan {};
      if (mapping.revision < 1 || mapping.bodySize < kBody || mapping._reserved != 0 ||
          mapping.alphaSource > REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB || mapping.vertexColor > REMIXAPI_VERTEX_COLOR_MULTIPLY_RGB) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      if (albedoInfo != nullptr &&
          (albedoInfo->revision < 1 || albedoInfo->bodySize < kAlbedoBodyRevision1 || albedoInfo->paletteInput > REMIXAPI_PALETTE_INPUT_B ||
           (albedoInfo->paletteFlags & ~kKnownPaletteFlags) != 0 || !isFiniteValue(albedoInfo->paletteGamma) ||
           albedoInfo->paletteGamma < 0.f || !isFiniteValue(albedoInfo->paletteShade) || albedoInfo->paletteShade < 0.f)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      // The band fields are read from revision 2 bodies only.
      const bool readBands = albedoInfo != nullptr && albedoInfo->revision >= 2 && albedoInfo->bodySize >= kAlbedoBody;
      const uint32_t paletteBands = readBands ? albedoInfo->paletteBands : 0u;
      const float paletteRowEnd = readBands ? albedoInfo->paletteRowEnd : 0.f;
      if (paletteBands > REMIXAPI_MAX_PALETTE_BANDS || !isFiniteValue(paletteRowEnd)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const remixapi_TextureSlot* const slots[] = {
        &mapping.albedo, &mapping.normal, &mapping.roughness, &mapping.metallic, &mapping.emissive, &mapping.alpha,
        &mapping.height,
      };
      for (const remixapi_TextureSlot* slot : slots) {
        if (!slotReadable(*slot)) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
      }
      for (float value : mapping.albedoTint) {
        if (!isFiniteValue(value) || value < 0.f) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
      }
      if (!isFiniteValue(mapping.albedoFloor) || mapping.albedoFloor < 0.f || !isFiniteValue(mapping.paletteRow)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      out.vertexColor = mapping.vertexColor;

      // All zero means no tint.
      float tint[3] = { mapping.albedoTint[0], mapping.albedoTint[1], mapping.albedoTint[2] };
      if (tint[0] == 0.f && tint[1] == 0.f && tint[2] == 0.f) {
        tint[0] = tint[1] = tint[2] = 1.f;
      }
      const bool useFloor = mapping.albedoFloor > 0.f;
      if (!useFloor) {
        out.albedoTint[0] = tint[0];
        out.albedoTint[1] = tint[1];
        out.albedoTint[2] = tint[2];
      }

      // Albedo and opacity.
      const remixapi_TextureSlot& albedo = mapping.albedo;
      const remixapi_TextureSlot& alpha = mapping.alpha;
      // Color slots read R, G and B, and have no gamma flag: they are read as the material reads them.
      if ((albedo.flags & REMIXAPI_TEXTURE_SLOT_FLAG_SRGB) != 0 || albedo.encoding != REMIXAPI_TEXTURE_ENCODING_NONE ||
          alpha.encoding != REMIXAPI_TEXTURE_ENCODING_NONE) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      // The alpha slot's texture is read only as the alpha source.
      if ((alpha.texture != 0) != (mapping.alphaSource == REMIXAPI_ALPHA_SOURCE_SLOT)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const bool albedoAsItIs = unchanged(albedo) && mapping.alphaSource == REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA &&
                                unchanged(alpha) && mapping.paletteTexture == 0 && !useFloor;
      if (albedo.texture == 0) {
        // Without a texture there is nothing to map: the material's own albedo and opacity apply.
        const bool opacityOwn = mapping.alphaSource == REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA ||
                                mapping.alphaSource == REMIXAPI_ALPHA_SOURCE_NONE;
        if (!unchanged(albedo) || !unchanged(alpha) || !opacityOwn || mapping.paletteTexture != 0 || useFloor) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
      } else if (albedoAsItIs) {
        out.textures[kAlbedo] = albedo.texture;
      } else {
        Prep prep;
        prep.output = kAlbedo;
        prep.sources[0] = albedo.texture;
        colorChannels(albedo, prep);
        switch (mapping.alphaSource) {
        case REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA:
        case REMIXAPI_ALPHA_SOURCE_ALBEDO_LUMINANCE:
        {
          remixapi_TextureSlot read = alpha;
          read.channel = mapping.alphaSource == REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA ? REMIXAPI_TEXTURE_CHANNEL_A
                                                                                    : REMIXAPI_TEXTURE_CHANNEL_LUMINANCE;
          prep.channels[3] = scalarChannel(read, MATERIAL_TEXTURE_PREP_FROM_SOURCE0);
          break;
        }
        case REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB:
        {
          remixapi_TextureSlot read = alpha;
          read.channel = MATERIAL_TEXTURE_PREP_CHANNEL_MAX_RGB;
          prep.channels[3] = scalarChannel(read, MATERIAL_TEXTURE_PREP_FROM_SOURCE0);
          break;
        }
        case REMIXAPI_ALPHA_SOURCE_SLOT:
          prep.sources[1] = alpha.texture;
          prep.channels[3] = scalarChannel(alpha, MATERIAL_TEXTURE_PREP_FROM_SOURCE1);
          break;
        default:
          prep.channels[3] = MATERIAL_TEXTURE_PREP_FROM_ONE;
          break;
        }
        prep.scales[3] = slotScale(alpha);
        prep.biases[3] = alpha.bias;
        if (mapping.paletteTexture != 0) {
          prep.palette = mapping.paletteTexture;
          prep.paletteRow = mapping.paletteRow;
          prep.flags |= MATERIAL_TEXTURE_PREP_USE_PALETTE;
          if (albedoInfo != nullptr) {
            prep.flags |= albedoInfo->paletteInput << MATERIAL_TEXTURE_PREP_PALETTE_INPUT_SHIFT;
            prep.flags |= (albedoInfo->paletteFlags & REMIXAPI_PALETTE_FLAG_INPUT_SRGB) != 0 ? MATERIAL_TEXTURE_PREP_PALETTE_INPUT_SRGB : 0u;
            prep.flags |= (albedoInfo->paletteFlags & REMIXAPI_PALETTE_FLAG_LINEAR) != 0 ? MATERIAL_TEXTURE_PREP_PALETTE_LINEAR : 0u;
            prep.paletteGamma = albedoInfo->paletteGamma == 0.f ? 1.f : albedoInfo->paletteGamma;
            prep.paletteShade = albedoInfo->paletteShade;
          }
          if (paletteBands > 1) {
            prep.paletteBands = paletteBands;
            prep.paletteRowEnd = paletteRowEnd;
          }
        }
        if (useFloor) {
          prep.tint[0] = tint[0];
          prep.tint[1] = tint[1];
          prep.tint[2] = tint[2];
          prep.floorValue = mapping.albedoFloor;
          prep.flags |= MATERIAL_TEXTURE_PREP_USE_FLOOR;
        }
        prep.encoding = uint8_t(HostTextureEncoding::None);
        if (albedoInfo != nullptr && albedoInfo->madeHash != 0) {
          prep.key = albedoInfo->madeHash;
          prep.sharedKey = true;
        }
        addPrep(material, std::move(prep), out);
      }

      // Normal: X from R or A, Y from G.
      const remixapi_TextureSlot& normal = mapping.normal;
      if ((normal.channel != REMIXAPI_TEXTURE_CHANNEL_R && normal.channel != REMIXAPI_TEXTURE_CHANNEL_A) ||
          (normal.flags & REMIXAPI_TEXTURE_SLOT_FLAG_SRGB) != 0 ||
          (normal.encoding != REMIXAPI_TEXTURE_ENCODING_NONE && normal.encoding != REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const bool normalAsItIs = normal.channel == REMIXAPI_TEXTURE_CHANNEL_R && normal.flags == 0;
      if (normal.texture == 0) {
        if (!normalAsItIs || normal.encoding != REMIXAPI_TEXTURE_ENCODING_NONE) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
      } else if (normalAsItIs && normal.encoding == REMIXAPI_TEXTURE_ENCODING_NONE) {
        out.textures[kNormal] = normal.texture;
      } else {
        Prep prep;
        prep.output = kNormal;
        prep.sources[0] = normal.texture;
        prep.encoding = normal.encoding == REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY
                      ? uint8_t(HostTextureEncoding::NormalTangentXY) : kSourceEncoding;
        if (normalAsItIs) {
          // Only the encoding differs: a second name for the texture, nothing made.
          prep.alias = true;
        } else {
          remixapi_TextureSlot x = normal;
          x.flags = 0;
          remixapi_TextureSlot y = normal;
          y.channel = REMIXAPI_TEXTURE_CHANNEL_G;
          prep.channels[0] = scalarChannel(x, MATERIAL_TEXTURE_PREP_FROM_SOURCE0);
          prep.channels[1] = scalarChannel(y, MATERIAL_TEXTURE_PREP_FROM_SOURCE0);
          prep.channels[2] = MATERIAL_TEXTURE_PREP_FROM_ONE;
          prep.channels[3] = MATERIAL_TEXTURE_PREP_FROM_ONE;
        }
        addPrep(material, std::move(prep), out);
      }

      if (!planScalar(material, kRoughness, mapping.roughness, out) ||
          !planScalar(material, kMetallic, mapping.metallic, out) ||
          !planScalar(material, kHeight, mapping.height, out)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }

      // Emissive: a color slot.
      const remixapi_TextureSlot& emissive = mapping.emissive;
      if ((emissive.flags & REMIXAPI_TEXTURE_SLOT_FLAG_SRGB) != 0 || emissive.encoding != REMIXAPI_TEXTURE_ENCODING_NONE) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      if (emissive.texture == 0) {
        if (!unchanged(emissive)) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
      } else if (unchanged(emissive)) {
        out.textures[kEmissive] = emissive.texture;
      } else {
        Prep prep;
        prep.output = kEmissive;
        prep.sources[0] = emissive.texture;
        colorChannels(emissive, prep);
        prep.channels[3] = MATERIAL_TEXTURE_PREP_FROM_ONE;
        addPrep(material, std::move(prep), out);
      }
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }

    void releaseMaterial(DxvkContext& ctx, uint64_t material) {
      std::vector<uint64_t> keys;
      {
        std::lock_guard lock { s_madeMutex };
        const auto found = s_madeTextures.find(material);
        if (found == s_madeTextures.end()) {
          return;
        }
        keys = std::move(found->second);
        s_madeTextures.erase(found);
      }
      // The material holds its textures until it is made again or destroyed, so only the texture table's entries go,
      // once no other material holds them.
      RtxTextureManager& textureManager = ctx.getCommonObjects()->getTextureManager();
      for (uint64_t key : keys) {
        {
          std::lock_guard lock { s_madeMutex };
          const auto holders = s_madeHolders.find(key);
          if (holders != s_madeHolders.end()) {
            if (--holders->second != 0) {
              continue;
            }
            s_madeHolders.erase(holders);
          }
        }
        TextureRef ref;
        if (textureManager.findTextureByUniqueKey(size_t(key), ref)) {
          textureManager.releaseTexture(ref);
        }
      }
    }

    void runPlan(DxvkContext& ctx, uint64_t material, const Plan& plan) {
      releaseMaterial(ctx, material);
      if (plan.preps.empty()) {
        return;
      }
      RtxTextureManager& textureManager = ctx.getCommonObjects()->getTextureManager();
      std::vector<uint64_t> made;
      made.reserve(plan.preps.size());
      for (const Prep& prep : plan.preps) {
        // A texture under a key that the caller gave is made once and shared. A live texture under that key that no
        // material made is the caller's own, and the material reads it as it is.
        if (prep.sharedKey) {
          bool held = false;
          {
            std::lock_guard lock { s_madeMutex };
            const auto holders = s_madeHolders.find(prep.key);
            if (holders != s_madeHolders.end()) {
              ++holders->second;
              held = true;
            }
          }
          if (held) {
            made.push_back(prep.key);
            continue;
          }
          TextureRef existing;
          if (textureManager.findTextureByUniqueKey(size_t(prep.key), existing)) {
            ONCE(Logger::warn(str::format("[RemixApi] Material 0x", std::hex, material, ": its made albedo's hash 0x", prep.key,
                                          std::dec, " names a texture that the caller created, so nothing is made for it.")));
            continue;
          }
        }
        TextureRef source0;
        TextureRef source1;
        TextureRef palette;
        const bool found = findTexture(ctx, prep.sources[0], source0) &&
                           (prep.sources[1] == 0 || findTexture(ctx, prep.sources[1], source1)) &&
                           (prep.palette == 0 || findTexture(ctx, prep.palette, palette));
        if (!found) {
          Logger::warn(str::format("[RemixApi] Material 0x", std::hex, material, std::dec,
                                   ": a texture of its mapping is not live, so its input ", prep.output,
                                   " keeps no texture. Create the textures before the material."));
          continue;
        }
        const HostTextureEncoding encoding = prep.encoding == kSourceEncoding
                                           ? source0.getHostEncoding() : static_cast<HostTextureEncoding>(prep.encoding);
        Rc<DxvkImageView> view;
        if (prep.alias) {
          view = Rc<DxvkImageView>(source0.getImageView());
        } else {
          view = makeTexture(ctx, prep, source0.getImageView(), source1.getImageView(), palette.getImageView());
          if (view == nullptr) {
            Logger::err(str::format("[RemixApi] Material 0x", std::hex, material, std::dec,
                                    ": the texture of its input ", prep.output, " could not be made."));
            continue;
          }
          view->image()->setHash(prep.key);
        }
        uint32_t index = 0;
        textureManager.addTexture(TextureRef(view, size_t(prep.key), prep.key, encoding), 0, false, index);
        made.push_back(prep.key);
        std::lock_guard lock { s_madeMutex };
        ++s_madeHolders[prep.key];
      }
      if (!made.empty()) {
        std::lock_guard lock { s_madeMutex };
        s_madeTextures[material] = std::move(made);
      }
    }

    bool textureFormatSupported(DxvkDevice* device, uint32_t format) {
      const bool table = remixapi_discovery::textureFormatSupported(format);
      if (device == nullptr || !table) {
        return table;
      }
      const VkFormatProperties properties = device->adapter()->formatProperties(static_cast<VkFormat>(format));
      const bool sampled = (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
      if (!sampled) {
        ONCE(Logger::warn(str::format("[RemixApi] The device cannot sample VkFormat ", format,
                                      ", which the shared texture format table lists.")));
      }
      return sampled;
    }

    void clear() {
      std::lock_guard lock { s_madeMutex };
      s_madeTextures.clear();
      s_madeHolders.clear();
    }
  }
}
