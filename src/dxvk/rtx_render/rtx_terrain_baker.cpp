/*
* Copyright (c) 2023-2026, NVIDIA CORPORATION. All rights reserved.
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

#include "rtx_terrain_baker.h"

#include "dxvk_device.h"
#include "../dxvk_perf_counters.h"
#include "../tracy/Tracy.hpp"
#include "dxvk_scoped_annotation.h"
#include "rtx_frontend_interface.h"
#include "rtx_ground_ratio.h"
#include "rtx_level_budget.h"
#include "rtx_material_probe.h"
#include "rtx_shader_manager.h"
#include "rtx/pass/terrain_baking/ground_ratio_binding_indices.h"
#include "../../util/log/log.h"
#include "../../util/util_string.h"

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <rtx_shaders/ground_ratio_resolve.h>
#include "rtx_imgui.h"
#include "rtx_option.h"
#include "rtx_replacement_material_texture_type.h"
#include "rtx_texture.h"
#include "rtx_texture_manager.h"
#include "rtx_matrix_helpers.h"


namespace {
  // By default, a value of 1.f will have 0 displacement.
  const float kDefaultNeutralHeight = 1.f;

  static_assert(uint32_t(dxvk::frontend::RasterChannel::Color) == ReplacementMaterialTextureCategory::AlbedoOpacity &&
                uint32_t(dxvk::frontend::RasterChannel::Raw) == ReplacementMaterialTextureCategory::SecondaryRaw &&
                uint32_t(dxvk::frontend::RasterChannel::Scaled) == ReplacementMaterialTextureCategory::SecondaryScaled &&
                uint32_t(dxvk::frontend::RasterChannel::Octahedral) == ReplacementMaterialTextureCategory::SecondaryOctahedralEncoded);

  dxvk::frontend::RasterChannel channelOf(ReplacementMaterialTextureType::Enum textureType) {
    switch (textureType) {
    case ReplacementMaterialTextureType::Normal:
    case ReplacementMaterialTextureType::Tangent:
      return dxvk::frontend::RasterChannel::Octahedral;
    case ReplacementMaterialTextureType::Roughness:
    case ReplacementMaterialTextureType::Metallic:
    case ReplacementMaterialTextureType::Emissive:
      return dxvk::frontend::RasterChannel::Raw;
    case ReplacementMaterialTextureType::Height:
      return dxvk::frontend::RasterChannel::Scaled;
    default:
      return dxvk::frontend::RasterChannel::Color;
    }
  }
}

namespace dxvk {

  namespace {
    // Compiled on first use, so the ground bake costs no pipeline compile while it is off.
    class GroundRatioResolveShader : public ManagedShader {
      SHADER_SOURCE(GroundRatioResolveShader, VK_SHADER_STAGE_COMPUTE_BIT, ground_ratio_resolve)

      PUSH_CONSTANTS(GroundRatioArgs)

      BEGIN_PARAMETER()
        TEXTURE2D(GROUND_RATIO_BINDING_PLAIN)
        TEXTURE2D(GROUND_RATIO_BINDING_WHITE)
        TEXTURE2D(GROUND_RATIO_BINDING_BLACK)
        RW_TEXTURE2D(GROUND_RATIO_BINDING_CASCADE)
        TEXTURE2D(GROUND_RATIO_BINDING_DEPTH)
        RW_TEXTURE2D(GROUND_RATIO_BINDING_HEIGHT)
      END_PARAMETER()
    };

    ground_ratio::Factor groundFactor(VkBlendFactor factor) {
      using ground_ratio::Factor;
      switch (factor) {
      case VK_BLEND_FACTOR_ZERO: return Factor::Zero;
      case VK_BLEND_FACTOR_ONE: return Factor::One;
      case VK_BLEND_FACTOR_SRC_COLOR: return Factor::SrcColor;
      case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: return Factor::InvSrcColor;
      case VK_BLEND_FACTOR_SRC_ALPHA: return Factor::SrcAlpha;
      case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: return Factor::InvSrcAlpha;
      case VK_BLEND_FACTOR_DST_COLOR: return Factor::DstColor;
      case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR: return Factor::InvDstColor;
      case VK_BLEND_FACTOR_DST_ALPHA: return Factor::DstAlpha;
      case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA: return Factor::InvDstAlpha;
      default: return Factor::Unsupported;
      }
    }

    // Ground bake timestamps of one sampled frame: a pair per ground draw, at most this many pairs.
    constexpr uint32_t kGroundTimedDraws = 128;
    // The sampled frame's timestamps are read this many frames later, when its submission has run.
    constexpr uint32_t kGroundReadDelayFrames = 8;
    // A stats line, and a sampled frame, every this many frames.
    constexpr uint32_t kGroundStatsFrames = 300;
    // GroundStats::sampledFrame: the next frame that bakes ground is to be timed.
    constexpr uint32_t kGroundSampleNext = UINT32_MAX - 1;
  }

  uint32_t getMipLevels(ReplacementMaterialTextureType::Enum textureType, const VkExtent3D& extent) {
    switch (textureType) {
    case ReplacementMaterialTextureType::Height:
      // height maps need to be created with mip levels for quad tree POM support.
      return static_cast<uint32_t>(std::floor(std::log2(std::max(extent.width, extent.height))));
      break;

    default:
      return 1;
      break;
    }
  }

  VkFormat getTextureFormat(ReplacementMaterialTextureType::Enum textureType) {
    switch (textureType) {
    case ReplacementMaterialTextureType::Normal:
    case ReplacementMaterialTextureType::Tangent:
      return VK_FORMAT_R8G8B8A8_SNORM;
      break;

    case ReplacementMaterialTextureType::AlbedoOpacity:
    case ReplacementMaterialTextureType::Emissive:
      return VK_FORMAT_R8G8B8A8_UNORM;
      break;

      // R16
    case ReplacementMaterialTextureType::Height:
    case ReplacementMaterialTextureType::Roughness:
    case ReplacementMaterialTextureType::Metallic:
      return VK_FORMAT_R8_UNORM;
      break;

    default:
      assert(0);
      return VK_FORMAT_UNDEFINED;
      break;
    }
  }

  VkClearColorValue TerrainBaker::getClearColor(ReplacementMaterialTextureType::Enum textureType) {
    const float prevFrameTotalHeight = m_prevFrameMaxDisplaceIn + m_prevFrameMaxDisplaceOut;
    float neutral_height = prevFrameTotalHeight != 0.f ? m_prevFrameMaxDisplaceIn / prevFrameTotalHeight : kDefaultNeutralHeight;
    switch (textureType) {
    case ReplacementMaterialTextureType::Height:
      // height maps should be cleared to neutral_height, which keeps the displaced surface identical to the original surface.
      // The height texture should be single channel, so only the first value actually matters.
      return { neutral_height, neutral_height, neutral_height, neutral_height };
      break;

    default:
      return { 0.0f, 0.0f, 0.0f, 0.0f };
      break;
    }
  }

  bool TerrainBaker::isPSReplacementSupportEnabled(const frontend::RasterDrawInfo& info) {
    if (info.programmablePixelShader) {
      return Material::replacementSupportInPS() && 
             Material::replacementSupportInPS_programmableShaders() &&
             info.channelDecode;
    } else {
      return Material::replacementSupportInPS() && Material::replacementSupportInPS_fixedFunction();
    }
  }

  // Gathers available textures from a replacement material and 
  // runs a compute shader to convert them into a compatible format for baking
  bool TerrainBaker::gatherAndPreprocessReplacementTextures(Rc<RtxContext> ctx,
                                                            const frontend::RasterDrawInfo& info,
                                                            OpaqueMaterialData* replacementMaterial,
                                                            std::vector<RtxGeometryUtils::TextureConversionInfo>& replacementTextures) {
    if (!replacementMaterial) {
      return false;
    }

    SceneManager& sceneManager = ctx->getSceneManager();
    Resources& resourceManager = ctx->getResourceManager();
    const bool hasTexcoords = info.texcoords;
    Rc<DxvkContext> dxvkCtx = ctx;

    // Opacity texture is currently required for blending to work. 
    // Scenarios where blending does not require a colorOpacity texture or 
    // replacement material is using a colorOpacity constant are not currently supported
    if (!replacementMaterial->getAlbedoOpacityTexture().isValid()) {
      ONCE(Logger::warn(str::format("[RTX Texture Baker] Replacement material for ", info.materialKey, " does not have a color opacity texture.",
                                    " This scenario is not currently supported by the texture baker. Ignoring the replacement material.")));
      return false;
    }

    if (!info.secondTexture) {
      ONCE(Logger::warn(str::format("[RTX Texture Baker] Legacy material for ", info.materialKey, " has a second color texture.",
                                    "Only single texture legacy materials are supported. Ignoring the second color texture.")));
    }

    // Ensures a texture stays in VidMem
    auto trackAndFinalizeTexture = [&](TextureRef& texture) {
      uint32_t unusedTextureIndex;
      sceneManager.trackTexture(texture, unusedTextureIndex, hasTexcoords);
    };

    // Track the source albedo opacity texture to keep it in VidMem as it's needed for baking
    trackAndFinalizeTexture(replacementMaterial->getAlbedoOpacityTexture());

    // A texture that is not loaded (for example out of video memory) has no view to bake from.
    if (!replacementMaterial->getAlbedoOpacityTexture().getImageView()) {
      return false;
    }

    const DxvkImageCreateInfo& aoImageInfo = replacementMaterial->getAlbedoOpacityTexture().getImageView()->imageInfo();

    // Returns a scaled down the extent that fits within the max resolution constraint preserving the aspect ratio (barring float to integer conversion errors)
    auto calculateScaledResolution2D = [&](VkExtent3D extent, const uint32_t maxResolutionPerDimension) {
      const float scalingFactor = 
        std::min(
          1.f,     // Don't scale up the input dimensions
          1 / std::max(
            extent.width / static_cast<float>(maxResolutionPerDimension),
            extent.height / static_cast<float>(maxResolutionPerDimension)));

      extent.width = static_cast<uint32_t>(extent.width * scalingFactor);
      extent.height = static_cast<uint32_t>(extent.height * scalingFactor);

      return extent;
    };

    auto addValidTexture = [&](TextureRef& texture, ReplacementMaterialTextureType::Enum textureType) {

      if (!texture.isValid()) {
        return;
      }

      // Track the source material texture to keep it in VidMem while it's being used for baking.
      // This needs to be done prior to checking for having valid views 
      // since the views are not created until the texture is promoted
      trackAndFinalizeTexture(texture);

      if (!texture.getImageView()) {
        return;
      }

      TextureRef& source = textureType == ReplacementMaterialTextureType::Emissive ? encodedTexture(ctx, texture) : texture;

      RtxGeometryUtils::TextureConversionInfo& conversionInfo = replacementTextures.emplace_back();
      conversionInfo.type = textureType;
      conversionInfo.sourceTexture = &source;
      
      if (textureType == ReplacementMaterialTextureType::Height) {
        // Normalize the displaceIn and displaceOut to the previous frame's displacement range.
        const float prevFrameTotalHeight = m_prevFrameMaxDisplaceIn + m_prevFrameMaxDisplaceOut;
        const float materialTotalHeight = replacementMaterial->getDisplaceIn() + replacementMaterial->getDisplaceOut();

        conversionInfo.scale = prevFrameTotalHeight <= 0.f ? 0.f : materialTotalHeight / prevFrameTotalHeight;
        // We want to subtract the original neutral displacement, then scale the values, then add the new neutral displacement.
        conversionInfo.offset = -1.f * (materialTotalHeight == 0.f ? kDefaultNeutralHeight : (replacementMaterial->getDisplaceIn() / materialTotalHeight));
        m_currFrameMaxDisplaceIn = std::max(m_currFrameMaxDisplaceIn, replacementMaterial->getDisplaceIn());
        m_currFrameMaxDisplaceOut = std::max(m_currFrameMaxDisplaceOut, replacementMaterial->getDisplaceOut());
      }

      if (isPSReplacementSupportEnabled(info)) {
        conversionInfo.targetTexture = TextureRef(source.getImageView());
      } else {
        const DxvkImageCreateInfo& imageInfo = texture.getImageView()->imageInfo();
        const VkExtent3D& extent = imageInfo.extent;

        const VkExtent3D adjustedExtent = calculateScaledResolution2D(extent, Material::maxResolutionToUseForReplacementMaterials());

        TextureKey textureKey;
        textureKey.width = adjustedExtent.width;
        textureKey.height = adjustedExtent.height;
        textureKey.textureType = textureType;
        XXH64_hash_t textureKeyHash = textureKey.calculateHash();

        auto textureIter = m_stagingTextureCache.find(textureKeyHash);

        // Staging texture must be 4 channel as the 4th channel will contain opacity
        VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;

        if (textureType == ReplacementMaterialTextureType::Normal ||
            textureType == ReplacementMaterialTextureType::Tangent) {
          format = VK_FORMAT_R8G8B8A8_SNORM;
        }

        // No matching cached texture found, create a new one
        if (textureIter == m_stagingTextureCache.end()) {
          textureIter =
            m_stagingTextureCache.emplace(
              textureKeyHash,
              Resources::createImageResource(dxvkCtx, "terrain baking: staging replacement texture", adjustedExtent,
                                             format, 1, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0)).first;
        }

        conversionInfo.targetTexture = TextureRef(textureIter->second.view);

        // Track lifetime of the resource now since targetTexture object is about to get destroyed
        ctx->getCommandList()->trackResource<DxvkAccess::Write>(textureIter->second.image);
      }
    };

    // Gather all replacement textures that need to be preprocessed
    replacementTextures.reserve(ReplacementMaterialTextureType::Count);

    if (Material::bakeSecondaryPBRTextures()) {
      addValidTexture(replacementMaterial->getNormalTexture(), ReplacementMaterialTextureType::Normal);
      addValidTexture(replacementMaterial->getTangentTexture(), ReplacementMaterialTextureType::Tangent);
      addValidTexture(replacementMaterial->getHeightTexture(), ReplacementMaterialTextureType::Height);
      addValidTexture(replacementMaterial->getRoughnessTexture(), ReplacementMaterialTextureType::Roughness);
      addValidTexture(replacementMaterial->getMetallicTexture(), ReplacementMaterialTextureType::Metallic);
      addValidTexture(replacementMaterial->getEmissiveColorTexture(), ReplacementMaterialTextureType::Emissive);


      if (!isPSReplacementSupportEnabled(info)) {
        // Pre-process textures to be compatible with baking
        ctx->getCommonObjects()->metaGeometryUtils().decodeAndAddOpacity(ctx, replacementMaterial->getAlbedoOpacityTexture(), replacementTextures);
      }
    }

    // Add the remaining albedo opacity which does not needed to be preprocessed to the texture list for baking.
    RtxGeometryUtils::TextureConversionInfo& conversionInfo = replacementTextures.emplace_back();
    conversionInfo.type = ReplacementMaterialTextureType::AlbedoOpacity;
    conversionInfo.sourceTexture = nullptr;
    // Only bakeGroundRatio encodes a draw's colour on its way into the cascades, and it uses no replacement textures. This
    // also holds for a ground draw it left to this bake.
    conversionInfo.targetTexture = encodedTexture(ctx, replacementMaterial->getAlbedoOpacityTexture());

    // Move albedo opacity to the front of the baking queue as the baking aborts if baking of albedo opacity texture fails
    if (replacementTextures.size() > 1) {
      std::swap(replacementTextures.front(), replacementTextures.back());
    }

    return true;
  }

  TextureRef& TerrainBaker::encodedTexture(const Rc<RtxContext>& ctx, TextureRef& texture) {
    const DxvkImageView* view = texture.getImageView();
    if (!RtxOptions::linearizeSrgbTextures() || view == nullptr || !TextureUtils::isSRGB(view->info().format) ||
        (view->imageInfo().flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) == 0) {
      return texture;
    }
    EncodedTexture& encoded = m_encodedTextures[view->cookie()];
    if (!encoded.texture.isValid()) {
      DxvkImageViewCreateInfo viewInfo = view->info();
      viewInfo.format = TextureUtils::toUNORM(viewInfo.format);
      encoded.texture = TextureRef(ctx->getDevice()->createImageView(view->image(), viewInfo));
    }
    encoded.lastFrame = ctx->getDevice()->getCurrentFrameId();
    return encoded.texture;
  }

  bool TerrainBaker::bakeGroundRatio(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState, const frontend::RasterDrawInfo& info,
                                     const std::function<void(const frontend::RasterPass&)>& draw) {
    const DxvkOmAttachmentBlend& gameBlend = dxvkCtxState.gp.state.omBlend[0];
    ground_ratio::Blend blend;
    blend.enabled = gameBlend.blendEnable() != VK_FALSE;
    blend.srcColor = groundFactor(gameBlend.srcColorBlendFactor());
    blend.dstColor = groundFactor(gameBlend.dstColorBlendFactor());
    blend.srcAlpha = groundFactor(gameBlend.srcAlphaBlendFactor());
    blend.dstAlpha = groundFactor(gameBlend.dstAlphaBlendFactor());
    blend.writeMask = gameBlend.colorWriteMask();
    blend.srgb = info.groundSrgb;
    blend.paintsShown = info.groundPaintsShown;
    const DxvkDsInfo& gameDepth = dxvkCtxState.gp.state.ds;
    ground_ratio::Depth depth;
    depth.test = gameDepth.enableDepthTest() != VK_FALSE;
    depth.write = gameDepth.enableDepthWrite() != VK_FALSE;
    depth.op = uint32_t(gameDepth.depthCompareOp());
    const bool additive = gameBlend.colorBlendOp() == VK_BLEND_OP_ADD && gameBlend.alphaBlendOp() == VK_BLEND_OP_ADD;
    if (!blend.supported() || (blend.enabled && !additive)) {
      ++m_groundStats.unsupportedBlend;
      return false;
    }

    // The levels the draw covers take its inputs; it is drawn into those of them that bake in this frame.
    const uint32_t frame = ctx->getDevice()->getCurrentFrameId();
    const uint64_t inputs = drawInputs(dxvkCtxState, info, nullptr, frame);
    std::vector<ground_ratio::Rect> coveredLevels(m_bakingParams.numCascades);
    bool anyLevel = false;
    for (uint32_t iCascade = 0; iCascade < m_bakingParams.numCascades; iCascade++) {
      const Matrix4 worldToClip = m_bakingParams.bakingCameraOrthoProjection[iCascade] * m_bakingParams.sceneView;
      coveredLevels[iCascade] = ground_ratio::footprint(worldToClip, info.groundMin, info.groundMax,
                                                        m_bakingParams.cascadeLevelResolution.width);
      if (!coveredLevels[iCascade].empty()) {
        addLevelInputs(iCascade, inputs);
        if (iCascade < m_levels.size()) {
          LevelState& level = m_levels[iCascade];
          LevelDraw& levelDraw = level.frameDraws.emplace_back();
          levelDraw.inputs = inputs;
          levelDraw.min = info.groundMin;
          levelDraw.max = info.groundMax;
          for (const ground_ratio::Rect& rect : level.bakeRects) {
            anyLevel = anyLevel || (level.bakes && !ground_ratio::intersect(coveredLevels[iCascade], rect).empty());
          }
        } else {
          anyLevel = true;
        }
      }
    }

    ScopedGpuProfileZone(ctx, "Terrain Baker: Ground Ratio");
    RtxTextureManager& textureManager = ctx->getCommonObjects()->getTextureManager();
    const RtxMipmap::Resource& cascades = getTerrainTexture(ctx, textureManager, ReplacementMaterialTextureType::AlbedoOpacity,
                                                            m_bakingParams.cascadeMapResolution.width, m_bakingParams.cascadeMapResolution.height);
    // A storage image view holds one mip level: the top one, which the cascades' mip chain is made from afterwards.
    const Rc<DxvkImageView>& cascadeTop = cascades.views.empty() ? cascades.view : cascades.views[0];
    if (cascadeTop == nullptr) {
      return false;
    }
    m_materialTextures[ReplacementMaterialTextureType::AlbedoOpacity].markAsBaked();
    m_groundStats.bakedThisFrame = true;
    if (!anyLevel) {
      ++m_groundStats.skippedDraws;
      return true;
    }

    prepareGroundLevels(ctx);
    if (m_groundPlain.image == nullptr) {
      Rc<DxvkContext> context(ctx.ptr());
      const VkExtent3D extent { ground_ratio::kTileSize, ground_ratio::kTileSize, 1 };
      DxvkImageCreateInfo depthInfo;
      depthInfo.type = VK_IMAGE_TYPE_2D;
      depthInfo.format = VK_FORMAT_D32_SFLOAT;
      depthInfo.flags = 0;
      depthInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
      depthInfo.extent = extent;
      depthInfo.numLayers = 1;
      depthInfo.mipLevels = 1;
      depthInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      depthInfo.stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
      depthInfo.access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
      depthInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
      depthInfo.layout = VK_IMAGE_LAYOUT_GENERAL;
      m_groundDepth = ctx->getDevice()->createImage(depthInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                    DxvkMemoryStats::Category::RTXRenderTarget, "ground ratio depth");
      DxvkImageViewCreateInfo depthViewInfo;
      depthViewInfo.type = VK_IMAGE_VIEW_TYPE_2D;
      depthViewInfo.format = VK_FORMAT_D32_SFLOAT;
      depthViewInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
      depthViewInfo.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
      depthViewInfo.minLevel = 0;
      depthViewInfo.numLevels = 1;
      depthViewInfo.minLayer = 0;
      depthViewInfo.numLayers = 1;
      m_groundDepthView = ctx->getDevice()->createImageView(m_groundDepth, depthViewInfo);
      ctx->changeImageLayout(m_groundDepth, VK_IMAGE_LAYOUT_GENERAL);
      m_groundPlain = Resources::createImageResource(context, "ground ratio plain", extent, VK_FORMAT_R16G16B16A16_SFLOAT, 1,
                                                     VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
      m_groundWhite = Resources::createImageResource(context, "ground ratio white", extent, VK_FORMAT_R16G16B16A16_SFLOAT, 1,
                                                     VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
      m_groundBlack = Resources::createImageResource(context, "ground ratio black", extent, VK_FORMAT_R16G16B16A16_SFLOAT, 1,
                                                     VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    }

    // The next frame that bakes ground after a stats line is timed.
    if (m_groundStats.sampledFrame == kGroundSampleNext) {
      m_groundStats.sampledFrame = frame;
    }
    const bool timed = frame == m_groundStats.sampledFrame && m_groundStats.queriesUsed + 2 <= kGroundTimedDraws * 2;
    if (timed) {
      if (m_groundStats.queries.size() < m_groundStats.queriesUsed + 2) {
        m_groundStats.queries.push_back(ctx->getDevice()->createGpuQuery(VK_QUERY_TYPE_TIMESTAMP, 0, 0));
        m_groundStats.queries.push_back(ctx->getDevice()->createGpuQuery(VK_QUERY_TYPE_TIMESTAMP, 0, 0));
      }
      ctx->writeTimestamp(m_groundStats.queries[m_groundStats.queriesUsed]);
    }

    // The passes write the draw's raw output. The D3D9 push constants hold its alpha test reference.
    const RtxContext::RasterStateSnapshot snapshot = ctx->saveRasterState();
    ctx->setRawOutputState();
    ctx->setPushConstantBank(DxvkPushConstantBank::D3D9);

    // The resolve's resource slots are the frontend's too, so they are put back after every dispatch.
    constexpr uint32_t kResolveSlots[] = { GROUND_RATIO_BINDING_PLAIN, GROUND_RATIO_BINDING_WHITE, GROUND_RATIO_BINDING_BLACK,
                                           GROUND_RATIO_BINDING_CASCADE, GROUND_RATIO_BINDING_DEPTH, GROUND_RATIO_BINDING_HEIGHT };
    constexpr uint32_t kResolveSlotCount = sizeof(kResolveSlots) / sizeof(kResolveSlots[0]);
    std::array<DxvkShaderResourceSlot, kResolveSlotCount> savedSlots;
    for (uint32_t i = 0; i < kResolveSlotCount; ++i) {
      savedSlots[i] = ctx->getShaderResourceSlot(kResolveSlots[i]);
    }

    VkClearColorValue sentinel;
    for (float& channel : sentinel.float32) {
      channel = ground_ratio::kSentinel;
    }
    VkImageSubresourceRange range = {};
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1;
    range.layerCount = 1;
    VkImageSubresourceRange depthRange = range;
    depthRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;

    // The plain pass keeps the draw's nearest fragment per texel, top down; the white and black passes take the same
    // fragments by testing equal against it. Which way the baking projection's depth grows decides the nearer side.
    const Matrix4& levelZero = m_bakingParams.bakingCameraOrthoProjection[0];
    const Vector4 higher = levelZero * Vector4(0.f, 0.f, -1.f, 1.f);
    const Vector4 lower = levelZero * Vector4(0.f, 0.f, -2.f, 1.f);
    const bool depthFlip = higher.z / higher.w > lower.z / lower.w;
    VkStencilOpState keep {};
    keep.failOp = VK_STENCIL_OP_KEEP;
    keep.passOp = VK_STENCIL_OP_KEEP;
    keep.depthFailOp = VK_STENCIL_OP_KEEP;
    keep.compareOp = VK_COMPARE_OP_ALWAYS;
    DxvkDepthStencilState nearest {};
    nearest.enableDepthTest = VK_TRUE;
    nearest.enableDepthWrite = VK_TRUE;
    nearest.enableStencilTest = VK_FALSE;
    nearest.depthCompareOp = depthFlip ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL;
    nearest.stencilOpFront = keep;
    nearest.stencilOpBack = keep;
    DxvkDepthStencilState same = nearest;
    same.enableDepthWrite = VK_FALSE;
    same.depthCompareOp = VK_COMPARE_OP_EQUAL;
    VkClearDepthStencilValue farthest {};
    farthest.depth = depthFlip ? 0.f : 1.f;

    frontend::RasterPass pass;
    pass.kind = frontend::RasterPassKind::TerrainCascade;
    pass.worldToView = m_bakingParams.sceneView;
    pass.viewToWorld = m_bakingParams.inverseSceneView;
    pass.channel = frontend::RasterChannel::Color;
    const int32_t levelWidth = int32_t(m_bakingParams.cascadeLevelResolution.width);
    const int32_t levelHeight = int32_t(m_bakingParams.cascadeLevelResolution.height);
    const frontend::GroundPass passes[3] = { frontend::GroundPass::Plain, frontend::GroundPass::White, frontend::GroundPass::Black };
    const Resources::Resource* targets[3] = { &m_groundPlain, &m_groundWhite, &m_groundBlack };

    const ground_ratio::BlockGrid grid = ground_ratio::blockGrid(uint32_t(levelWidth), uint32_t(levelHeight));
    const ground_ratio::Rect wholeLevel { 0, 0, levelWidth, levelHeight };
    for (uint32_t iCascade = 0; iCascade < m_bakingParams.numCascades; iCascade++) {
      if (coveredLevels[iCascade].empty() || !levelBakes(iCascade)) {
        continue;
      }
      LevelState* level = iCascade < m_levels.size() ? &m_levels[iCascade] : nullptr;
      const ground_ratio::Rect* rects = level != nullptr ? level->bakeRects.data() : &wholeLevel;
      const size_t rectCount = level != nullptr ? level->bakeRects.size() : 1;
      for (size_t iRect = 0; iRect < rectCount; ++iRect) {
        const ground_ratio::Rect covered = ground_ratio::intersect(coveredLevels[iCascade], rects[iRect]);
        if (covered.empty()) {
          continue;
        }
        const int32_t cascadeY = int32_t(iCascade / m_bakingParams.cascadeMapSize.x);
        const int32_t cascadeX = int32_t(iCascade) - cascadeY * int32_t(m_bakingParams.cascadeMapSize.x);
        constexpr size_t kMaxGroundWrites = 4096;
        if (MaterialProbe::logCensus() && frame == m_groundStats.sampledFrame && m_groundWrites.size() < kMaxGroundWrites) {
          GroundWrite& write = m_groundWrites.emplace_back();
          write.surface = info.groundSurface;
          write.level = iCascade;
          write.x0 = covered.x0;
          write.y0 = covered.y0;
          write.x1 = covered.x1;
          write.y1 = covered.y1;
          write.blended = blend.enabled;
          write.depthTest = depth.test;
          write.depthWrite = depth.write;
          write.depthOp = depth.op;
        }
        for (const ground_ratio::Tile& tile : ground_ratio::tiles(covered)) {
          ++m_groundStats.tiles;
          ++m_levelStats.frameTiles;
          if (level != nullptr) {
            uint16_t& blockTiles = level->frameBlockTiles[grid.blockOf(tile.originX, tile.originY)];
            blockTiles = std::min<uint16_t>(blockTiles + 1, kUnknownTiles - 1);
          }
          // The white and black passes can discard other texels than the plain one, so none of them keeps another tile's.
          ctx->clearColorImage(m_groundPlain.image, sentinel, range);
          ctx->clearColorImage(m_groundWhite.image, VkClearColorValue {}, range);
          ctx->clearColorImage(m_groundBlack.image, VkClearColorValue {}, range);
          ctx->clearDepthStencilImage(m_groundDepth, farthest, depthRange);
          // The cascade's viewport, moved so the tile's origin is texel 0, with the cascade's flipped y.
          const VkViewport viewport { float(-tile.originX), float(levelHeight - tile.originY), float(levelWidth), float(-levelHeight), 0.f, 1.f };
          const VkRect2D scissor { { tile.covered.x0 - tile.originX, tile.covered.y0 - tile.originY },
                                   { uint32_t(tile.covered.x1 - tile.covered.x0), uint32_t(tile.covered.y1 - tile.covered.y0) } };
          for (uint32_t p = 0; p < 3; ++p) {
            DxvkRenderTargets target;
            target.color[0].view = targets[p]->view;
            target.color[0].layout = VK_IMAGE_LAYOUT_GENERAL;
            target.depth.view = m_groundDepthView;
            target.depth.layout = VK_IMAGE_LAYOUT_GENERAL;
            ctx->bindRenderTargets(target);
            ctx->setViewports(1, &viewport, &scissor);
            ctx->setDepthStencilState(p == 0 ? nearest : same);
            pass.index = iCascade;
            pass.viewToProjection = m_bakingParams.bakingCameraOrthoProjection[iCascade];
            pass.groundPass = passes[p];
            draw(pass);
          }

          GroundRatioArgs args {};
          args.scratchOrigin = int2(tile.covered.x0 - tile.originX, tile.covered.y0 - tile.originY);
          args.cascadeOrigin = int2(cascadeX * levelWidth + tile.covered.x0, cascadeY * levelHeight + tile.covered.y0);
          args.extent = uint2(uint32_t(tile.covered.x1 - tile.covered.x0), uint32_t(tile.covered.y1 - tile.covered.y0));
          args.blendEnabled = blend.enabled ? 1u : 0u;
          args.writeMask = blend.writeMask;
          args.srcColor = uint32_t(blend.srcColor);
          args.dstColor = uint32_t(blend.dstColor);
          args.srcAlpha = uint32_t(blend.srcAlpha);
          args.dstAlpha = uint32_t(blend.dstAlpha);
          args.sentinel = ground_ratio::kSentinel;
          args.minResponse = ground_ratio::kMinResponse;
          // Every plain colour counts as dark where the shader shows its paints.
          args.darkPlain = blend.paintsShown ? std::numeric_limits<float>::max() : ground_ratio::kDarkPlain;
          args.debugOutput = uint32_t(std::clamp(MaterialProbe::groundDebugOutput(), 0, 5));
          const Vector3 writer = ground_ratio::surfaceColour(info.groundSurface);
          args.writerR = writer.x;
          args.writerG = writer.y;
          args.writerB = writer.z;
          args.srgb = blend.srgb ? 1u : 0u;
          args.depthTest = depth.test ? 1u : 0u;
          args.depthWrite = depth.write ? 1u : 0u;
          args.depthOp = depth.op;
          args.depthFlip = depthFlip ? 1u : 0u;
          args.depthTolerance = depth.tolerance;
          args.maxHeight = ground_ratio::kMaxHeight;
          ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, GroundRatioResolveShader::getShader());
          ctx->bindResourceView(GROUND_RATIO_BINDING_PLAIN, m_groundPlain.view, nullptr);
          ctx->bindResourceView(GROUND_RATIO_BINDING_WHITE, m_groundWhite.view, nullptr);
          ctx->bindResourceView(GROUND_RATIO_BINDING_BLACK, m_groundBlack.view, nullptr);
          ctx->bindResourceView(GROUND_RATIO_BINDING_CASCADE, cascadeTop, nullptr);
          ctx->bindResourceView(GROUND_RATIO_BINDING_DEPTH, m_groundDepthView, nullptr);
          ctx->bindResourceView(GROUND_RATIO_BINDING_HEIGHT, m_groundHeight.view, nullptr);
          ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
          ctx->pushConstants(0, sizeof(args), &args);
          ctx->dispatch((args.extent.x + GROUND_RATIO_THREADS - 1) / GROUND_RATIO_THREADS,
                        (args.extent.y + GROUND_RATIO_THREADS - 1) / GROUND_RATIO_THREADS, 1);
          ctx->setPushConstantBank(DxvkPushConstantBank::D3D9);
          for (uint32_t i = 0; i < kResolveSlotCount; ++i) {
            ctx->getShaderResourceSlot(kResolveSlots[i]) = savedSlots[i];
            ctx->bindResourceSampler(kResolveSlots[i], savedSlots[i].sampler);
          }
        }
      }
    }

    ctx->restoreRasterState(snapshot);
    if (timed) {
      ctx->writeTimestamp(m_groundStats.queries[m_groundStats.queriesUsed + 1]);
      m_groundStats.queriesUsed += 2;
      ++m_groundStats.sampledDraws;
    }
    ++m_groundStats.draws;
    return true;
  }

  void TerrainBaker::ensureGroundMoved(Rc<RtxContext> ctx, const VkExtent3D& size, VkFormat format) {
    if (m_groundMoved.image == nullptr || m_groundMoved.image->info().extent.width != size.width ||
        m_groundMoved.image->info().extent.height != size.height || m_groundMoved.image->info().format != format) {
      Rc<DxvkContext> context(ctx.ptr());
      m_groundMoved = Resources::createImageResource(context, "ground moved level", size, format);
    }
  }

  void TerrainBaker::prepareGroundLevels(Rc<RtxContext> ctx) {
    const uint32_t frame = ctx->getDevice()->getCurrentFrameId();
    const RtxMipmap::Resource& cascades = m_materialTextures[ReplacementMaterialTextureType::AlbedoOpacity].texture;
    if (!MaterialProbe::enable() || !MaterialProbe::bakeGround() || m_groundLevelsPrepared == frame || !cascades.isValid()) {
      return;
    }
    m_groundLevelsPrepared = frame;
    const VkExtent3D extent = cascades.image->info().extent;
    if (m_groundHeight.image == nullptr || m_groundHeight.image->info().extent.width != extent.width ||
        m_groundHeight.image->info().extent.height != extent.height) {
      Rc<DxvkContext> context(ctx.ptr());
      VkClearColorValue empty {};
      empty.float32[0] = ground_ratio::kEmptyHeight;
      m_groundHeight = Resources::createImageResource(context, "ground height", VkExtent3D { extent.width, extent.height, 1 },
                                                      VK_FORMAT_R16_UNORM, 1, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0,
                                                      VK_IMAGE_USAGE_STORAGE_BIT, empty);
    }
    const Rc<DxvkImageView>& cascadeTop = cascades.views.empty() ? cascades.view : cascades.views[0];
    const uint32_t width = m_bakingParams.cascadeLevelResolution.width;
    const uint32_t height = m_bakingParams.cascadeLevelResolution.height;
    VkClearValue colour {};
    colour.color = getClearColor(ReplacementMaterialTextureType::AlbedoOpacity);
    VkClearValue empty {};
    empty.color.float32[0] = ground_ratio::kEmptyHeight;
    for (uint32_t iCascade = 0; iCascade < m_bakingParams.numCascades; iCascade++) {
      if (!levelBakes(iCascade)) {
        continue;
      }
      const uint32_t cascadeY = iCascade / m_bakingParams.cascadeMapSize.x;
      const uint32_t cascadeX = iCascade - cascadeY * m_bakingParams.cascadeMapSize.x;
      const VkOffset3D offset { int32_t(cascadeX * width), int32_t(cascadeY * height), 0 };
      const VkExtent3D size { width, height, 1 };
      // The level's last paint stays where the level still covers it, so a draw without light (ground_ratio::resolveTexel)
      // keeps it. Any draw that shows its paint writes over it.
      const LevelState* level = iCascade < m_levels.size() ? &m_levels[iCascade] : nullptr;
      ground_ratio::LevelShift shift;
      const bool sameTexels = level != nullptr && iCascade < m_bakingParams.levelPlaces.size() &&
                              level->bakedTexels.offset.x == offset.x && level->bakedTexels.offset.y == offset.y &&
                              level->bakedTexels.extent.width == width && level->bakedTexels.extent.height == height;
      const bool keeps = sameTexels && ground_ratio::levelShift(level->bakedPlace, m_bakingParams.levelPlaces[iCascade], width, height, shift);
      const VkImageSubresourceLayers top { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
      // A level that cannot keep its paint bakes whole. decideLevels sees to that, but should a part of a level be due
      // here, it bakes whole from the draws still to come and again in the next frame.
      if (!keeps && level != nullptr && (level->bakeRects.size() != 1 || level->bakeRects[0].x0 != 0 || level->bakeRects[0].y0 != 0 ||
                                         level->bakeRects[0].x1 != int32_t(width) || level->bakeRects[0].y1 != int32_t(height))) {
        LevelState& state = m_levels[iCascade];
        state.uncoveredOnly = false;
        state.wholeOnly = true;
        state.rebake = true;
        setBakeRects(iCascade, ground_ratio::blockGrid(width, height).allBlocks());
      }
      if (level != nullptr && keeps) {
        movePaint(iCascade, shift);
      } else if (level != nullptr) {
        clearPaint(m_levels[iCascade]);
      }
      ground_ratio::PaintMove resize;
      if (!keeps && sameTexels && ground_ratio::paintResize(level->bakedPlace, m_bakingParams.levelPlaces[iCascade], width, height, resize)) {
        // A level of another size takes its old paint along, scaled. It counts as unpainted and bakes whole in this frame, so
        // only ground that no draw paints in this frame still shows it.
        ensureGroundMoved(ctx, size, cascades.image->info().format);
        ctx->copyImage(m_groundMoved.image, top, VkOffset3D {}, cascades.image, top, offset, size);
        ctx->clearImageView(cascadeTop, offset, size, VK_IMAGE_ASPECT_COLOR_BIT, colour);
        VkImageBlit region {};
        region.srcSubresource = top;
        region.srcOffsets[0] = VkOffset3D { resize.from.x0, resize.from.y0, 0 };
        region.srcOffsets[1] = VkOffset3D { resize.from.x1, resize.from.y1, 1 };
        region.dstSubresource = top;
        region.dstOffsets[0] = VkOffset3D { offset.x + resize.to.x0, offset.y + resize.to.y0, 0 };
        region.dstOffsets[1] = VkOffset3D { offset.x + resize.to.x1, offset.y + resize.to.y1, 1 };
        const VkComponentMapping identity { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                                            VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };
        ctx->blitImage(cascades.image, identity, m_groundMoved.image, identity, region, VK_FILTER_LINEAR);
      } else if (!keeps) {
        ctx->clearImageView(cascadeTop, offset, size, VK_IMAGE_ASPECT_COLOR_BIT, colour);
      } else if (shift.x != 0 || shift.y != 0) {
        ensureGroundMoved(ctx, size, cascades.image->info().format);
        const ground_ratio::PaintMove move = ground_ratio::paintMove(shift, width, height);
        const VkExtent3D overlap { uint32_t(move.to.x1 - move.to.x0), uint32_t(move.to.y1 - move.to.y0), 1 };
        const VkOffset3D from { offset.x + move.from.x0, offset.y + move.from.y0, 0 };
        const VkOffset3D to { offset.x + move.to.x0, offset.y + move.to.y0, 0 };
        ctx->copyImage(m_groundMoved.image, top, VkOffset3D {}, cascades.image, top, from, overlap);
        ctx->clearImageView(cascadeTop, offset, size, VK_IMAGE_ASPECT_COLOR_BIT, colour);
        ctx->copyImage(cascades.image, top, to, m_groundMoved.image, top, VkOffset3D {}, overlap);
      }
      // Only the texels that bake take new heights. The ground ratio resolve reads and writes no others.
      if (level == nullptr) {
        ctx->clearImageView(m_groundHeight.view, offset, size, VK_IMAGE_ASPECT_COLOR_BIT, empty);
        continue;
      }
      for (const ground_ratio::Rect& rect : level->bakeRects) {
        const VkOffset3D rectOffset { offset.x + rect.x0, offset.y + rect.y0, 0 };
        const VkExtent3D rectSize { uint32_t(rect.x1 - rect.x0), uint32_t(rect.y1 - rect.y0), 1 };
        ctx->clearImageView(m_groundHeight.view, rectOffset, rectSize, VK_IMAGE_ASPECT_COLOR_BIT, empty);
      }
    }
  }

  uint64_t TerrainBaker::drawInputs(const DxvkContextState& dxvkCtxState, const frontend::RasterDrawInfo& info,
                                    const OpaqueMaterialData* replacementMaterial, uint32_t frame) const {
    // A draw whose inputs are unknown counts as changed in every frame.
    if (info.bakeInputs == 0 || info.geometry == nullptr) {
      const uint64_t parts[2] = { frame, uint64_t(m_levelStats.baked + m_levelStats.skipped) };
      return XXH3_64bits(parts, sizeof(parts));
    }
    uint64_t key = info.bakeInputs;
    const auto mix = [&key](const auto& value) {
      key = XXH3_64bits_withSeed(&value, sizeof(value), key);
    };
    const GeometryHashes& hashes = info.geometry->hashes;
    const uint64_t geometry[5] = { hashes[HashComponents::VertexPosition], hashes[HashComponents::VertexTexcoord],
                                   hashes[HashComponents::Indices], hashes[HashComponents::VertexLayout],
                                   hashes[HashComponents::VertexShader] };
    mix(geometry);
    mix(info.objectToWorld);
    // A ratio bake takes its paint from the slots in bakeInputs. The material only names the texture the draw shows without
    // the bake, which changes when the draw is measured.
    if (!info.groundRatio) {
      mix(info.materialKey);
    }
    const DxvkOmAttachmentBlend& blend = dxvkCtxState.gp.state.omBlend[0];
    const uint32_t states[9] = { blend.blendEnable(), uint32_t(blend.srcColorBlendFactor()), uint32_t(blend.dstColorBlendFactor()),
                                 uint32_t(blend.colorBlendOp()), uint32_t(blend.srcAlphaBlendFactor()),
                                 uint32_t(blend.dstAlphaBlendFactor()), uint32_t(blend.alphaBlendOp()), blend.colorWriteMask(),
                                 uint32_t(MaterialProbe::groundDebugOutput()) };
    mix(states);
    const uint32_t ground[2] = { info.groundRatio ? 1u : 0u, info.groundSrgb ? 1u : 0u };
    mix(ground);
    mix(info.groundMin);
    mix(info.groundMax);
    if (replacementMaterial != nullptr) {
      const uintptr_t material = reinterpret_cast<uintptr_t>(replacementMaterial);
      const float displace[3] = { replacementMaterial->getDisplaceIn(), replacementMaterial->getDisplaceOut(),
                                  Material::Properties::displaceInFactor() };
      const uint32_t encodesTextures = RtxOptions::linearizeSrgbTextures() ? 1u : 0u;
      mix(material);
      mix(displace);
      mix(encodesTextures);
    }
    return key;
  }

  void TerrainBaker::addLevelInputs(uint32_t level, uint64_t inputs) {
    if (level < m_levels.size()) {
      m_levels[level].frameInputs = XXH3_64bits_withSeed(&inputs, sizeof(inputs), m_levels[level].frameInputs);
    }
  }

  bool TerrainBaker::levelBakes(uint32_t level) const {
    return level >= m_levels.size() || m_levels[level].bakes;
  }

  void TerrainBaker::decideLevels() {
    m_levels.resize(m_bakingParams.numCascades);
    const bool kept = bakeOnlyChangedLevels() && !clearTerrainBeforeBaking() &&
                      m_materialTextures[ReplacementMaterialTextureType::AlbedoOpacity].texture.isValid();
    const bool ground = MaterialProbe::enable() && MaterialProbe::bakeGround();
    const VkExtent2D& texels = m_bakingParams.cascadeLevelResolution;
    const uint32_t allBlocks = ground_ratio::blockGrid(texels.width, texels.height).allBlocks();
    m_levelStats.frameTiles = 0;

    // One level in turn rebakes about once a second, so contents the draw keys do not see reach every level.
    constexpr uint32_t kRefreshFrames = 60;
    uint32_t refreshLevel = UINT32_MAX;
    if (kept && m_bakingParams.numCascades != 0 && m_bakingParams.frameIndex - m_lastRefreshFrame >= kRefreshFrames) {
      refreshLevel = m_refreshLevel++ % m_bakingParams.numCascades;
      m_lastRefreshFrame = m_bakingParams.frameIndex;
    }

    for (uint32_t i = 0; i < m_bakingParams.numCascades; i++) {
      LevelState& level = m_levels[i];
      struct {
        Matrix4 worldToClip;
        uint32_t resolution[2];
        uint32_t layout[3];
      } placement {};
      placement.worldToClip = m_bakingParams.bakingCameraOrthoProjection[i] * m_bakingParams.sceneView;
      placement.resolution[0] = m_bakingParams.cascadeLevelResolution.width;
      placement.resolution[1] = m_bakingParams.cascadeLevelResolution.height;
      placement.layout[0] = m_bakingParams.cascadeMapSize.x;
      placement.layout[1] = m_bakingParams.cascadeMapSize.y;
      placement.layout[2] = m_bakingParams.numCascades;
      level.placement = XXH3_64bits(&placement, sizeof(placement));
      level.frameInputs = 0;
      level.frameDraws.clear();
      level.frameBlocks = 0;
      level.frameBlockTiles.fill(0);
      level.bakeRects.clear();
      level.uncoveredOnly = false;
      level.decision = !kept ? LevelDecision::EveryLevel
                     : !level.valid ? LevelDecision::Unbaked
                     : level.bakedPlacement != level.placement ? LevelDecision::Recentred
                     : level.pendingBlocks != 0 ? LevelDecision::Spread
                     : i == refreshLevel ? LevelDecision::Refresh : LevelDecision::Kept;
      if (!kept || (level.pendingBlocks & ~allBlocks) != 0) {
        level.pendingBlocks = 0;
        level.spreading = false;
      }

      // Whether the level's paint can stay in its texels (prepareGroundLevels): the same texels in the atlas, the same
      // frame, and a move by whole texels.
      level.rebake = false;
      const uint32_t row = i / std::max(m_bakingParams.cascadeMapSize.x, 1u);
      const VkOffset2D offset { int32_t((i - row * m_bakingParams.cascadeMapSize.x) * texels.width), int32_t(row * texels.height) };
      const bool canKeep = ground && i < m_bakingParams.levelPlaces.size() && level.bakedFrame == m_bakingParams.levelFrames[i] &&
                           level.bakedTexels.extent.width == texels.width && level.bakedTexels.extent.height == texels.height &&
                           level.bakedTexels.offset.x == offset.x && level.bakedTexels.offset.y == offset.y &&
                           ground_ratio::levelShift(level.bakedPlace, m_bakingParams.levelPlaces[i], texels.width, texels.height, level.shift);
      const bool moved = canKeep && (level.shift.x != 0 || level.shift.y != 0);
      level.wholeOnly = !kept || !canKeep || moved;

      // A level that moved by whole texels bakes only the band it uncovered. Any other bake starts over with every block.
      // A level with unpainted texels under its draws (findUnpainted) bakes those blocks instead of only the band.
      if (level.decision == LevelDecision::Recentred && moved && bakeOnlyUncoveredTexels() && !level.unpaintedBlocks) {
        level.uncoveredOnly = true;
        level.keptRect = ground_ratio::keptTexels(level.shift, texels.width, texels.height);
        level.decision = LevelDecision::Uncovered;
      }
      if (level.decision == LevelDecision::Unbaked || level.decision == LevelDecision::Recentred || level.decision == LevelDecision::Refresh) {
        level.pendingBlocks = allBlocks;
        level.spreading = false;
      }
      if (kept && level.unpaintedBlocks && !level.uncoveredOnly) {
        if (level.decision == LevelDecision::Kept) {
          level.decision = LevelDecision::Spread;
        }
        level.pendingBlocks |= level.unpaintedBlocks & allBlocks;
      }
      level.bakes = level.decision != LevelDecision::Kept;
    }
    scheduleLevels(kept);
  }

  void TerrainBaker::scheduleLevels(bool kept) {
    const VkExtent2D& texels = m_bakingParams.cascadeLevelResolution;
    const ground_ratio::BlockGrid grid = ground_ratio::blockGrid(texels.width, texels.height);
    const int levelBudget = maxLevelBakesPerFrame();
    const int tileBudget = maxGroundTilesPerFrame();
    const bool tiles = kept && tileBudget > 0 && MaterialProbe::enable() && MaterialProbe::bakeGround();
    if (!kept || (!tiles && levelBudget <= 0)) {
      for (uint32_t i = 0; i < m_levels.size(); i++) {
        m_levels[i].waited = 0;
        if (m_levels[i].bakes) {
          setBakeRects(i, m_levels[i].uncoveredOnly ? 0u : m_levels[i].pendingBlocks != 0 ? m_levels[i].pendingBlocks : grid.allBlocks());
        }
      }
      return;
    }

    // Per level, whether its bake can wait while it is shown where it was made.
    std::vector<bool> urgent(m_levels.size(), false);
    uint32_t urgentBakes = 0;
    for (uint32_t i = 0; i < m_levels.size(); i++) {
      const LevelState& level = m_levels[i];
      const uint32_t row = i / m_bakingParams.cascadeMapSize.x;
      const VkOffset2D offset { int32_t((i - row * m_bakingParams.cascadeMapSize.x) * texels.width), int32_t(row * texels.height) };
      const bool sameTexels = level.bakedTexels.extent.width == texels.width && level.bakedTexels.extent.height == texels.height &&
                              level.bakedTexels.offset.x == offset.x && level.bakedTexels.offset.y == offset.y;
      const bool sameFrame = i < m_bakingParams.levelPlaces.size() && level.bakedFrame == m_bakingParams.levelFrames[i];
      bool canWait = sameTexels && sameFrame;
      if (canWait) {
        const ground_ratio::LevelPlace& now = m_bakingParams.levelPlaces[i];
        canWait = level_budget::canWait(level.bakedPlace.right, level.bakedPlace.forward, now.right, now.forward, now.halfWidth / 4.0);
      }
      urgent[i] = !canWait;
      if (urgent[i] && level.bakes) {
        const UrgentReason reason = level.bakedTexels.extent.width == 0 ? UrgentReason::NoBake
                                  : !sameTexels ? UrgentReason::TexelsMoved
                                  : !sameFrame ? UrgentReason::FrameChanged : UrgentReason::MovedFar;
        ++m_urgentReasons[size_t(reason)];
        ++urgentBakes;
      }
    }
    if (urgentBakes >= 3) {
      ++m_urgentFrames;
    }

    // Per level, the blocks that bake in this frame.
    std::vector<uint32_t> blocks(m_levels.size(), 0);
    if (tiles) {
      std::vector<level_budget::TileRequest> requests(m_levels.size());
      for (uint32_t i = 0; i < m_levels.size(); i++) {
        const LevelState& level = m_levels[i];
        level_budget::TileRequest& request = requests[i];
        request.wants = level.bakes;
        request.waited = level.waited;
        request.urgent = urgent[i];
        if (!level.bakes) {
          continue;
        }
        // A block not baked yet is expected to take as many tiles as the level's busiest known block, or one.
        uint32_t known = 0;
        bool anyKnown = false;
        for (uint32_t b = 0; b < grid.count(); b++) {
          if (level.blockTiles[b] != kUnknownTiles) {
            known = std::max<uint32_t>(known, level.blockTiles[b]);
            anyKnown = true;
          }
        }
        const auto cost = [&](uint32_t b) {
          return level.blockTiles[b] != kUnknownTiles ? uint32_t(level.blockTiles[b]) : anyKnown ? known : 1u;
        };
        if (level.uncoveredOnly) {
          // The band bakes in one go, at the cost of the blocks it touches.
          std::array<ground_ratio::Rect, 2> band;
          const uint32_t bandCount = ground_ratio::uncoveredTexels(level.shift, texels.width, texels.height, band);
          uint32_t total = 0;
          for (uint32_t b = 0; b < grid.count(); b++) {
            const ground_ratio::Rect rect = grid.block(b, texels.width, texels.height);
            for (uint32_t r = 0; r < bandCount; r++) {
              if (!ground_ratio::intersect(rect, band[r]).empty()) {
                total += cost(b);
              }
            }
          }
          request.whole = true;
          request.costs.push_back(total);
          continue;
        }
        request.whole = level.wholeOnly;
        for (const uint32_t b : bakeOrder(level, grid)) {
          request.costs.push_back(cost(b));
        }
        // Blocks with unpainted texels lead bakeOrder and bake in this frame. A level that bakes whole takes all of them.
        uint32_t unpainted = 0;
        for (uint32_t mask = level.unpaintedBlocks & level.pendingBlocks; mask; mask &= mask - 1) {
          ++unpainted;
        }
        request.required = request.whole && unpainted ? uint32_t(request.costs.size()) : unpainted;
      }
      const std::vector<uint32_t> taken = level_budget::scheduleTiles(requests, uint32_t(tileBudget));
      for (uint32_t i = 0; i < m_levels.size(); i++) {
        const LevelState& level = m_levels[i];
        if (taken[i] == 0) {
          continue;
        }
        if (level.uncoveredOnly) {
          blocks[i] = UINT32_MAX;
          continue;
        }
        const std::vector<uint32_t> order = bakeOrder(level, grid);
        for (uint32_t k = 0; k < taken[i] && k < order.size(); k++) {
          blocks[i] |= 1u << order[k];
        }
      }
    } else {
      std::vector<level_budget::Request> requests(m_levels.size());
      for (uint32_t i = 0; i < m_levels.size(); i++) {
        requests[i].wants = m_levels[i].bakes;
        requests[i].waited = m_levels[i].waited;
        requests[i].urgent = urgent[i] || m_levels[i].unpaintedBlocks;
      }
      const std::vector<bool> bakes = level_budget::schedule(requests, uint32_t(levelBudget));
      for (uint32_t i = 0; i < m_levels.size(); i++) {
        if (bakes[i] && m_levels[i].bakes) {
          blocks[i] = m_levels[i].uncoveredOnly ? UINT32_MAX : m_levels[i].pendingBlocks != 0 ? m_levels[i].pendingBlocks : grid.allBlocks();
        }
      }
    }

    for (uint32_t i = 0; i < m_levels.size(); i++) {
      LevelState& level = m_levels[i];
      if (blocks[i] != 0 || !level.bakes) {
        level.waited = 0;
        if (level.bakes) {
          setBakeRects(i, level.uncoveredOnly ? 0u : blocks[i]);
        }
        continue;
      }
      // The level shows its last bake at the place it was made until its turn comes.
      level.bakes = false;
      level.uncoveredOnly = false;
      level.decision = LevelDecision::Deferred;
      ++level.waited;
      m_bakingParams.cascadeOffsets[i] = Vector2 { float(0.5 * (level.bakedPlace.right - double(m_snapRight)) / m_levelZeroHalfWidth),
                                                   float(-0.5 * (level.bakedPlace.forward - double(m_snapForward)) / m_levelZeroHalfWidth) };
    }
  }

  void TerrainBaker::setBakeRects(uint32_t level, uint32_t blocks) {
    LevelState& state = m_levels[level];
    const VkExtent2D& texels = m_bakingParams.cascadeLevelResolution;
    const ground_ratio::BlockGrid grid = ground_ratio::blockGrid(texels.width, texels.height);
    state.bakeRects.clear();
    if (state.wholeOnly && !state.uncoveredOnly) {
      blocks = grid.allBlocks();
    }
    if (state.uncoveredOnly) {
      std::array<ground_ratio::Rect, 2> band;
      const uint32_t count = ground_ratio::uncoveredTexels(state.shift, texels.width, texels.height, band);
      state.bakeRects.assign(band.begin(), band.begin() + count);
      state.frameBlocks = 0;
      return;
    }
    state.frameBlocks = blocks & grid.allBlocks();
    if (state.frameBlocks == grid.allBlocks()) {
      state.bakeRects.push_back(ground_ratio::Rect { 0, 0, int32_t(texels.width), int32_t(texels.height) });
      return;
    }
    for (uint32_t b = 0; b < grid.count(); b++) {
      if ((state.frameBlocks >> b) & 1) {
        state.bakeRects.push_back(grid.block(b, texels.width, texels.height));
      }
    }
  }

  bool TerrainBaker::keptDrawsMatch(uint32_t level) const {
    const LevelState& state = m_levels[level];
    const Matrix4 worldToClip = m_bakingParams.bakingCameraOrthoProjection[level] * m_bakingParams.sceneView;
    const uint32_t resolution = m_bakingParams.cascadeLevelResolution.width;
    // The draws' keys over the kept texels, in draw order, both placed where the level is now.
    const auto overKept = [&](const std::vector<LevelDraw>& draws) {
      std::vector<uint64_t> keys;
      keys.reserve(draws.size());
      for (const LevelDraw& draw : draws) {
        if (draw.everywhere || !ground_ratio::intersect(ground_ratio::footprint(worldToClip, draw.min, draw.max, resolution), state.keptRect).empty()) {
          keys.push_back(draw.inputs);
        }
      }
      return keys;
    };
    return overKept(state.frameDraws) == overKept(state.bakedDraws);
  }

  std::vector<uint32_t> TerrainBaker::bakeOrder(const LevelState& level, const ground_ratio::BlockGrid& grid) {
    std::vector<uint32_t> order;
    for (const bool unpainted : { true, false }) {
      for (uint32_t b = 0; b < grid.count(); b++) {
        if (((level.pendingBlocks >> b) & 1) && (((level.unpaintedBlocks >> b) & 1) != 0) == unpainted) {
          order.push_back(b);
        }
      }
    }
    return order;
  }

  void TerrainBaker::clearPaint(LevelState& level) {
    for (std::vector<level_budget::Painted<ground_ratio::Rect>>& rects : level.painted) {
      rects.clear();
    }
  }

  uint64_t TerrainBaker::paintKey(const LevelDraw& draw) {
    // Draws without ground bounds share one key. Their inputs can change in every frame, which would keep every block
    // unpainted.
    if (draw.everywhere) {
      return 0;
    }
    const Vector3 bounds[2] = { draw.min, draw.max };
    return XXH3_64bits(bounds, sizeof(bounds));
  }

  void TerrainBaker::movePaint(uint32_t level, const ground_ratio::LevelShift& shift) {
    if (shift.x == 0 && shift.y == 0) {
      return;
    }
    LevelState& state = m_levels[level];
    const VkExtent2D& texels = m_bakingParams.cascadeLevelResolution;
    const ground_ratio::BlockGrid grid = ground_ratio::blockGrid(texels.width, texels.height);
    const ground_ratio::Rect kept = ground_ratio::keptTexels(shift, texels.width, texels.height);
    std::vector<level_budget::Painted<ground_ratio::Rect>> moved;
    for (std::vector<level_budget::Painted<ground_ratio::Rect>>& rects : state.painted) {
      for (const level_budget::Painted<ground_ratio::Rect>& p : rects) {
        const ground_ratio::Rect& r = p.rect;
        const ground_ratio::Rect to = ground_ratio::intersect(ground_ratio::Rect { r.x0 + shift.x, r.y0 + shift.y, r.x1 + shift.x, r.y1 + shift.y }, kept);
        if (!to.empty()) {
          moved.push_back({ to, p.draw });
        }
      }
      rects.clear();
    }
    for (uint32_t b = 0; b < grid.count() && b < state.painted.size(); b++) {
      const ground_ratio::Rect block = grid.block(b, texels.width, texels.height);
      for (const level_budget::Painted<ground_ratio::Rect>& p : moved) {
        level_budget::addPainted(state.painted[b], p.draw, ground_ratio::intersect(p.rect, block));
      }
    }
  }

  void TerrainBaker::addPaint(uint32_t level) {
    LevelState& state = m_levels[level];
    const VkExtent2D& texels = m_bakingParams.cascadeLevelResolution;
    const ground_ratio::BlockGrid grid = ground_ratio::blockGrid(texels.width, texels.height);
    const ground_ratio::Rect whole { 0, 0, int32_t(texels.width), int32_t(texels.height) };
    state.paintedWorldToClip = m_bakingParams.bakingCameraOrthoProjection[level] * m_bakingParams.sceneView;
    for (const LevelDraw& draw : state.frameDraws) {
      // Ground above or below the bake's depth range was cut. The next frame's range holds it (calculateBakingParameters).
      if (!draw.everywhere && cascadeMap.useTerrainBBOX() &&
          !ground_ratio::insideDepthRange(state.paintedWorldToClip, draw.min, draw.max)) {
        continue;
      }
      const ground_ratio::Rect covered = draw.everywhere ? whole : ground_ratio::footprint(state.paintedWorldToClip, draw.min, draw.max, texels.width);
      const uint64_t key = paintKey(draw);
      for (const ground_ratio::Rect& bakeRect : state.bakeRects) {
        const ground_ratio::Rect part = ground_ratio::intersect(covered, bakeRect);
        if (part.empty()) {
          continue;
        }
        for (uint32_t b = 0; b < grid.count() && b < state.painted.size(); b++) {
          level_budget::addPainted(state.painted[b], key, ground_ratio::intersect(part, grid.block(b, texels.width, texels.height)));
        }
      }
    }
  }

  uint32_t TerrainBaker::findUnpainted(uint32_t level) const {
    const LevelState& state = m_levels[level];
    const bool tracked = MaterialProbe::enable() && MaterialProbe::bakeGround() && bakeOnlyChangedLevels() && !clearTerrainBeforeBaking();
    if (!tracked || state.bakedTexels.extent.width == 0) {
      return 0;
    }
    // Draws the level holds a finished bake of were all painted.
    if (!state.spreading && state.pendingBlocks == 0 && state.frameInputs == state.bakedInputs) {
      return 0;
    }
    const VkExtent2D& texels = m_bakingParams.cascadeLevelResolution;
    const ground_ratio::BlockGrid grid = ground_ratio::blockGrid(texels.width, texels.height);
    const ground_ratio::Rect whole { 0, 0, int32_t(texels.width), int32_t(texels.height) };
    uint32_t unpainted = 0;
    for (const LevelDraw& draw : state.frameDraws) {
      const ground_ratio::Rect covered = draw.everywhere ? whole : ground_ratio::footprint(state.paintedWorldToClip, draw.min, draw.max, texels.width);
      if (covered.empty()) {
        continue;
      }
      const uint64_t key = paintKey(draw);
      for (uint32_t b = 0; b < grid.count() && b < state.painted.size(); b++) {
        if (((unpainted >> b) & 1) == 0 && !level_budget::paintedBy(state.painted[b], key, ground_ratio::intersect(covered, grid.block(b, texels.width, texels.height)))) {
          unpainted |= 1u << b;
        }
      }
    }
    return unpainted;
  }

  void TerrainBaker::endLevels(uint32_t frame) {
    // Only frames with terrain draws decide anything.
    if (m_bakingParams.frameIndex != frame) {
      return;
    }
    uint32_t baked = 0;
    m_levelDecisions.resize(m_levels.size());
    for (size_t i = 0; i < m_levels.size(); ++i) {
      ++m_levelDecisions[i][size_t(m_levels[i].decision)];
    }
    const VkExtent2D& texels = m_bakingParams.cascadeLevelResolution;
    const ground_ratio::BlockGrid grid = ground_ratio::blockGrid(texels.width, texels.height);
    // With the ground bake, a level whose paint was not moved in this frame (prepareGroundLevels) still lies where its
    // last bake put it, so it cannot count as baked at its new place. It bakes whole again.
    const bool unprepared = MaterialProbe::enable() && MaterialProbe::bakeGround() && m_groundLevelsPrepared != frame;
    for (uint32_t i = 0; i < m_levels.size(); ++i) {
      LevelState& level = m_levels[i];
      if (level.bakes && unprepared) {
        clearPaint(level);
        level.unpaintedBlocks = 0;
        level.bakedTexels = {};
        level.valid = false;
        level.pendingBlocks = 0;
        level.spreading = false;
        continue;
      }
      if (level.bakes) {
        const uint32_t row = i / m_bakingParams.cascadeMapSize.x;
        level.bakedPlace = i < m_bakingParams.levelPlaces.size() ? m_bakingParams.levelPlaces[i] : ground_ratio::LevelPlace();
        level.bakedTexels = { { int32_t((i - row * m_bakingParams.cascadeMapSize.x) * texels.width), int32_t(row * texels.height) }, texels };
        level.bakedPlacement = level.placement;
        level.bakedFrame = i < m_bakingParams.levelFrames.size() ? m_bakingParams.levelFrames[i] : 0;

        // The tiles each whole block took become its expected cost.
        for (uint32_t b = 0; b < grid.count() && b < level.blockTiles.size(); b++) {
          if ((level.frameBlocks >> b) & 1) {
            level.blockTiles[b] = std::min<uint16_t>(level.frameBlockTiles[b], kUnknownTiles - 1);
          }
        }

        // A band bake holds the bake of this frame's draws only when the draws over the texels it kept are those of the
        // bake that made them, and no spread bake was under way. Otherwise every block bakes again.
        bool complete = true;
        if (level.uncoveredOnly) {
          if (level.spreading || level.pendingBlocks != 0 || !keptDrawsMatch(i)) {
            level.pendingBlocks = grid.allBlocks();
            level.spreading = false;
            complete = false;
          }
        } else if (level.frameBlocks != grid.allBlocks() || level.spreading) {
          // A part of a spread bake. The blocks baked before it are stale when the draws changed since.
          if (level.spreading && level.frameInputs != level.pendingInputs) {
            level.pendingBlocks = grid.allBlocks();
          }
          level.pendingBlocks &= ~level.frameBlocks;
          level.pendingInputs = level.frameInputs;
          level.spreading = level.pendingBlocks != 0;
          complete = !level.spreading;
        } else {
          level.pendingBlocks = 0;
          level.spreading = false;
        }
        level.bakedInputs = level.frameInputs;
        addPaint(i);
        if (complete) {
          level.bakedDraws.swap(level.frameDraws);
        }
        // A level drawn into a cascade image made during the frame lacks the draws before it was made.
        level.valid = !m_cascadeCompositionChangedThisFrame && !level.rebake;
        ++baked;
      } else {
        // The level bakes in the next frame when this frame's draws differ from those it holds.
        level.valid = level.frameInputs == level.bakedInputs;
        // A cascade image made during the frame lost what a level that did not bake held.
        if (m_cascadeCompositionChangedThisFrame) {
          level.bakedTexels = {};
          level.valid = false;
        }
      }
      // A level that lost texels or missed draws counts none as painted, so every block a draw covers bakes next.
      if (m_cascadeCompositionChangedThisFrame || level.rebake) {
        clearPaint(level);
      }
      level.unpaintedBlocks = findUnpainted(i);
      if (!level.valid) {
        level.pendingBlocks = 0;
        level.spreading = false;
      }
    }
    m_levelStats.lastTiles = m_levelStats.frameTiles;
    m_levelStats.baked += baked;
    m_levelStats.skipped += m_levels.size() - baked;
    m_levelStats.lastBaked = baked;
    m_levelStats.lastLevels = uint32_t(m_levels.size());
    // The texture types a frame that baked marked stay marked while every level keeps its texels.
    if (baked != 0) {
      m_typesBaked = 0;
      for (uint32_t i = 0; i < ReplacementMaterialTextureType::Count; i++) {
        m_typesBaked |= m_materialTextures[i].numFramesToRetain == m_materialTextures[i].kNumFramesToRetainBakedTexture ? 1u << i : 0u;
      }
    }
  }

  void TerrainBaker::logLevelReport(bool write) {
    if (!write) {
      m_levelDecisions.clear();
      m_urgentReasons.fill(0);
      m_urgentFrames = 0;
      return;
    }
    std::string levels;
    for (size_t i = 0; i < m_levelDecisions.size(); ++i) {
      const auto& d = m_levelDecisions[i];
      levels += str::format(" level ", i, ": kept ", d[size_t(LevelDecision::Kept)], ", re-centred ", d[size_t(LevelDecision::Recentred)],
                            ", re-centred baking only the uncovered band ", d[size_t(LevelDecision::Uncovered)],
                            ", inputs changed or unbaked ", d[size_t(LevelDecision::Unbaked)],
                            ", continued a bake spread over frames ", d[size_t(LevelDecision::Spread)], ", periodic refresh ", d[size_t(LevelDecision::Refresh)],
                            ", every level bakes ", d[size_t(LevelDecision::EveryLevel)],
                            ", waited for the bake budget ", d[size_t(LevelDecision::Deferred)], ";");
    }
    Logger::report(str::format("[CaptureReport] ground bake, frames with terrain draws per level:", levels.empty() ? std::string(" none") : levels));
    const auto& u = m_urgentReasons;
    Logger::report(str::format("[CaptureReport] ground bake, level bakes that could not wait for the bake budget: held no bake ",
                               u[size_t(UrgentReason::NoBake)], ", texels in the cascade image moved ", u[size_t(UrgentReason::TexelsMoved)],
                               ", size or layout changed ", u[size_t(UrgentReason::FrameChanged)],
                               ", moved more than a grid cell ", u[size_t(UrgentReason::MovedFar)],
                               " | frames with three or more such levels ", m_urgentFrames));
    m_levelDecisions.clear();
    m_urgentReasons.fill(0);
    m_urgentFrames = 0;
  }

  void TerrainBaker::logGroundWriters(uint32_t frame) {
    // Per level, each surface whose bounding rectangle overlaps an earlier surface's, largest overlap first. The overlap
    // bounds the texels the later surface can have written over the earlier one; the debug output shows the real ones.
    static constexpr const char* kOps[] = { "never", "less", "equal", "less-equal", "greater", "not-equal", "greater-equal", "always" };
    struct Pair {
      size_t later;
      size_t earlier;
      int64_t texels;
    };
    std::unordered_map<uint64_t, Vector3> colours;
    for (uint32_t level = 0; level < m_bakingParams.numCascades; ++level) {
      std::vector<Pair> pairs;
      for (size_t j = 0; j < m_groundWrites.size(); ++j) {
        const GroundWrite& later = m_groundWrites[j];
        if (later.level != level) {
          continue;
        }
        colours.emplace(later.surface, ground_ratio::surfaceColour(later.surface));
        for (size_t i = 0; i < j; ++i) {
          const GroundWrite& earlier = m_groundWrites[i];
          if (earlier.level != level || earlier.surface == later.surface) {
            continue;
          }
          const int64_t w = int64_t((std::min)(later.x1, earlier.x1)) - (std::max)(later.x0, earlier.x0);
          const int64_t h = int64_t((std::min)(later.y1, earlier.y1)) - (std::max)(later.y0, earlier.y0);
          if (w > 0 && h > 0) {
            pairs.push_back({ j, i, w * h });
          }
        }
      }
      if (pairs.empty()) {
        continue;
      }
      std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.texels > b.texels; });
      constexpr size_t kPairsPerLevel = 16;
      std::string line = str::format("[TerrainBaker] ground writers in frame ", frame, ", level ", level, ", later surface over earlier, by texels where their boxes overlap (an upper bound):");
      for (size_t k = 0; k < pairs.size() && k < kPairsPerLevel; ++k) {
        const GroundWrite& later = m_groundWrites[pairs[k].later];
        const GroundWrite& earlier = m_groundWrites[pairs[k].earlier];
        line += str::format(" 0x", std::hex, later.surface, std::dec, later.blended ? " blended" : " opaque",
                            later.depthTest ? str::format(" test ", kOps[later.depthOp & 7]) : std::string(" no test"),
                            later.depthWrite ? " writes depth" : "", " over 0x", std::hex, earlier.surface, std::dec,
                            " (", pairs[k].texels, ");");
      }
      Logger::info(line);
    }
    if (!colours.empty()) {
      std::string line = "[TerrainBaker] ground writer colours (Baked Ground Shows: Which Surface Wrote Last):";
      for (const auto& [surface, colour] : colours) {
        line += str::format(" 0x", std::hex, surface, std::dec, " (", colour.x, ", ", colour.y, ", ", colour.z, ");");
      }
      Logger::info(line);
    }
  }

  void TerrainBaker::logGroundStats(Rc<DxvkContext> ctx) {
    const uint32_t frame = ctx->getDevice()->getCurrentFrameId();
    if (!MaterialProbe::logCensus() || !MaterialProbe::bakeGround()) {
      m_groundWrites.clear();
      return;
    }
    if (frame == m_groundStats.sampledFrame && !m_groundWrites.empty()) {
      logGroundWriters(frame);
    }
    m_groundWrites.clear();
    // Read the sampled frame's timestamps once its submission has run.
    if (m_groundStats.sampledFrame < kGroundSampleNext && frame >= m_groundStats.sampledFrame + kGroundReadDelayFrames) {
      double milliseconds = 0.0;
      bool ready = true;
      const double scale = ctx->getDevice()->adapter()->deviceProperties().limits.timestampPeriod * 1e-6;
      for (uint32_t i = 0; i + 1 < m_groundStats.queriesUsed && ready; i += 2) {
        DxvkQueryData begin {};
        DxvkQueryData end {};
        ready = m_groundStats.queries[i]->getData(begin) == DxvkGpuQueryStatus::Available &&
                m_groundStats.queries[i + 1]->getData(end) == DxvkGpuQueryStatus::Available;
        if (ready && end.timestamp.time >= begin.timestamp.time) {
          milliseconds += double(end.timestamp.time - begin.timestamp.time) * scale;
        }
      }
      if (ready) {
        m_groundStats.lastSampleMs = milliseconds;
        m_groundStats.lastSampleDraws = m_groundStats.sampledDraws;
        m_groundStats.lastSampleFrame = m_groundStats.sampledFrame;
        m_groundStats.sampledFrame = UINT32_MAX;
        m_groundStats.queriesUsed = 0;
        m_groundStats.sampledDraws = 0;
      }
    }
    // Only frames with ground draws count, baked or kept unchanged, so frames before the cascades exist, such as a loading
    // screen's, log nothing.
    if (!std::exchange(m_groundStats.bakedThisFrame, false)) {
      return;
    }
    if (++m_groundStats.frames < kGroundStatsFrames) {
      return;
    }
    const double frames = double(m_groundStats.frames);
    const auto megabytes = [](const Resources::Resource& resource) {
      if (resource.image == nullptr) {
        return 0.0;
      }
      const VkExtent3D extent = resource.image->info().extent;
      return double(extent.width) * extent.height * imageFormatInfo(resource.image->info().format)->elementSize / (1024.0 * 1024.0);
    };
    const RtxMipmap::Resource& cascades = m_materialTextures[ReplacementMaterialTextureType::AlbedoOpacity].texture;
    const double cascadeMegabytes = cascades.isValid()
      ? double(cascades.image->info().extent.width) * cascades.image->info().extent.height * 4.0 / (1024.0 * 1024.0) : 0.0;
    Logger::info(str::format("[TerrainBaker] ground over ", m_groundStats.frames, " frames with ground draws: ground draws baked ", double(m_groundStats.draws) / frames,
                             " per frame, scratch tiles ", double(m_groundStats.tiles) / frames, " per frame (3 issues and a resolve each)",
                             ", draws left to the plain bake for their blend state ", m_groundStats.unsupportedBlend,
                             ", ground draws skipped as unchanged ", double(m_groundStats.skippedDraws) / frames, " per frame",
                             " | cascade levels baked ", m_levelStats.baked, ", kept unchanged ", m_levelStats.skipped,
                             bakeOnlyChangedLevels() ? "" : " (every level bakes: rtx.terrainBaker.bakeOnlyChangedLevels is off)",
                             " | GPU ", m_groundStats.lastSampleMs < 0.0 ? std::string("not sampled yet")
                               : str::format(m_groundStats.lastSampleMs, " ms for the ", m_groundStats.lastSampleDraws,
                                             " ground draws of the last sampled baking frame (", frame - m_groundStats.lastSampleFrame,
                                             " frames ago", m_groundStats.draws == 0 ? ", nothing baked since the last line" : "", ")"),
                             " | memory: scratch ", megabytes(m_groundPlain) + megabytes(m_groundWhite) + megabytes(m_groundBlack) +
                               (m_groundDepth != nullptr ? 4.0 * ground_ratio::kTileSize * ground_ratio::kTileSize / (1024.0 * 1024.0) : 0.0),
                             " MB, height map ", megabytes(m_groundHeight), " MB, albedo cascades ", cascadeMegabytes, " MB (", m_bakingParams.numCascades, " levels of ",
                             m_bakingParams.cascadeLevelResolution.width, " squared)"));
    m_groundStats.draws = 0;
    m_groundStats.tiles = 0;
    m_groundStats.unsupportedBlend = 0;
    m_groundStats.skippedDraws = 0;
    m_groundStats.frames = 0;
    m_levelStats.baked = 0;
    m_levelStats.skipped = 0;
    if (m_groundStats.sampledFrame == UINT32_MAX) {
      m_groundStats.sampledFrame = kGroundSampleNext;
    }
  }

  bool TerrainBaker::bakeDrawCall(Rc<RtxContext> ctx,
                                  const DxvkContextState& dxvkCtxState,
                                  const frontend::RasterDrawInfo& info,
                                  const std::function<void(const frontend::RasterPass&)>& draw,
                                  OpaqueMaterialData* replacementMaterial,
                                  Matrix4& textureTransformOut) {

    ScopedGpuProfileZone(ctx, "Terrain Baker: Bake Draw Call");
    const perf::WorkScope workScope { perf::Work::GroundBake };
    const RtxContext::GpuSpan gpuSpan { *ctx, "GroundBake" };

    RtxTextureManager& textureManger = ctx->getCommonObjects()->getTextureManager();

    if (!Material::bakeReplacementMaterials()) {
      replacementMaterial = nullptr;
    }

    // Register mesh and preprocess state for baking for this frame
    registerTerrainMesh(ctx, dxvkCtxState, info);

    if (!debugDisableBinding()) {
      textureTransformOut = m_bakingParams.viewToCascade0TextureSpace;
    }

    if (debugDisableBaking()) {
      const bool isBaked =
        (debugDisableBinding() ? false : true) &&
        getTerrainTexture(ReplacementMaterialTextureType::AlbedoOpacity).view != nullptr;

      // Recreate material data as it will be needed and textures are available even though baking is currently disabled
      if (isBaked) {
        updateMaterialData(ctx);
      }

      return isBaked;
    }

    const auto keepBakedTextures = [this, &ctx] {
      for (uint32_t i = 0; i < ReplacementMaterialTextureType::Count; i++) {
        if (((m_typesBaked >> i) & 1) != 0 && m_materialTextures[i].texture.isValid()) {
          m_materialTextures[i].markAsBaked();
        }
      }
      updateMaterialData(ctx);
      return m_materialTextures[ReplacementMaterialTextureType::AlbedoOpacity].texture.isValid();
    };
    // Levels that bake in this frame move their paint and clear their texels before the first terrain draw, also when no
    // draw of the frame reaches the texels they bake, since they count as moved from now on (endLevels).
    for (uint32_t iCascade = 0; iCascade < m_levels.size(); iCascade++) {
      if (m_levels[iCascade].bakes) {
        prepareGroundLevels(ctx);
        break;
      }
    }

    if (info.keepsBakedGround) {
      return keepBakedTextures();
    }

    // A ground draw bakes its surface colour as the ratio of three passes, without replacement materials. A blend state
    // the resolve cannot reproduce bakes the draw as it is.
    if (info.groundRatio && bakeGroundRatio(ctx, dxvkCtxState, info, draw)) {
      updateMaterialData(ctx);
      return true;
    }

    // Every level takes the draw's inputs. While none of them bakes, the textures the last bake made stay bound.
    {
      const uint64_t inputs = drawInputs(dxvkCtxState, info, replacementMaterial, ctx->getDevice()->getCurrentFrameId());
      bool anyLevel = false;
      for (uint32_t iCascade = 0; iCascade < m_bakingParams.numCascades; iCascade++) {
        addLevelInputs(iCascade, inputs);
        if (iCascade < m_levels.size()) {
          LevelDraw& levelDraw = m_levels[iCascade].frameDraws.emplace_back();
          levelDraw.inputs = inputs;
          levelDraw.everywhere = true;
        }
        anyLevel = anyLevel || levelBakes(iCascade);
      }
      if (!anyLevel) {
        return keepBakedTextures();
      }
      prepareGroundLevels(ctx);
    }

    if (m_calculatingDisplaceInFactor && replacementMaterial != nullptr && (replacementMaterial->getDisplaceIn() > 0.f || replacementMaterial->getDisplaceOut() > 0.f)) {
      const float maxUvTileSize = RtxGeometryUtils::computeMaxUVTileSize(*info.geometry, info.objectToWorld);
      // This is the deepest any part of this mesh can go.
      const float maxInputDepth = maxUvTileSize * replacementMaterial->getDisplaceIn();
      // Ths is the highest any part of the mesh can go
      const float maxInputHeight = maxUvTileSize * replacementMaterial->getDisplaceOut();

      const float maxInputDisplacement = maxInputDepth + maxInputHeight;

      // The deepest the baked terrain can go.
      const float maxBakedDepth = 2 * RtxOptions::getMeterToWorldUnitScale() * cascadeMap.levelHalfWidth() * m_prevFrameMaxDisplaceIn;
      // The highest the baked terrain can go.
      const float maxBakedHeight = 2 * RtxOptions::getMeterToWorldUnitScale() * cascadeMap.levelHalfWidth() * m_prevFrameMaxDisplaceOut;

      const float maxBakedDisplacement = maxBakedDepth + maxBakedHeight;

      // Optimal displaceInFactor for this mesh (multiply the pixel value, divide the baked drawcall's displaceIn)
      const float displaceInFactor = maxBakedDisplacement / maxInputDisplacement;

      // Need the largest value from any of the meshes, or else the bottom
      m_calculatedDisplaceInFactor = std::max(m_calculatedDisplaceInFactor, displaceInFactor);
    }

    const float2 float2CascadeLevelResolution = float2 {
      static_cast<float>(m_bakingParams.cascadeLevelResolution.width),
      static_cast<float>(m_bakingParams.cascadeLevelResolution.height)
    };

    // Save viewports
    const uint32_t prevViewportCount = dxvkCtxState.gp.state.rs.viewportCount();
    const DxvkViewportState prevViewportState = dxvkCtxState.vp;

    // Save previous render targets
    DxvkRenderTargets prevRenderTargets = dxvkCtxState.om.renderTargets;

    // Gather replacement textures, if available, to be used for baking
    std::vector<RtxGeometryUtils::TextureConversionInfo> replacementTextures;
    bool bakeReplacementTextures = gatherAndPreprocessReplacementTextures(ctx, info, replacementMaterial, replacementTextures);

    const uint32_t numTexturesToBake = bakeReplacementTextures ? replacementTextures.size() : 1;

    // The frontend's pixel stage writes each channel itself, else every texture is baked as it was preprocessed.
    const bool decodeChannels = bakeReplacementTextures && isPSReplacementSupportEnabled(info);

    bool bakingResult = false;

    // The height value that corresponds to the original surface height.
    const float prevFrameTotalHeight = m_prevFrameMaxDisplaceIn + m_prevFrameMaxDisplaceOut;
    const float neutralDisplacement = prevFrameTotalHeight != 0.f ? m_prevFrameMaxDisplaceIn / prevFrameTotalHeight : kDefaultNeutralHeight;

    frontend::RasterPass pass;
    pass.kind = frontend::RasterPassKind::TerrainCascade;
    pass.worldToView = m_bakingParams.sceneView;
    pass.viewToWorld = m_bakingParams.inverseSceneView;

    // Bake all material textures
    for (uint32_t iTexture = 0; iTexture < numTexturesToBake; iTexture++) {

      ReplacementMaterialTextureType::Enum textureType = ReplacementMaterialTextureType::AlbedoOpacity;
      float texturePreOffset = 0.f;
      float textureScale = 1.f;

      // The frontend binds a source replacement texture to bake, if available.
      // Otherwise the legacy albedoOpacity texture that's already bound will be baked
      pass.texture = nullptr;
      pass.channel = frontend::RasterChannel::Color;
      pass.secondTexture = nullptr;
      if (bakeReplacementTextures) {
        TextureRef& replacementTexture = replacementTextures[iTexture].targetTexture;
        textureType = replacementTextures[iTexture].type;
        textureScale = replacementTextures[iTexture].scale;
        texturePreOffset = replacementTextures[iTexture].offset;
        pass.texture = replacementTexture.getImageView();

        if (decodeChannels) {
          pass.channel = channelOf(textureType);

          // A non-albedo channel reads the albedo opacity texture as the second texture
          if (textureType != ReplacementMaterialTextureType::AlbedoOpacity) {
            if (!info.secondTextureSlot) {
              ONCE(Logger::err("[RTX Terrain Baker] Failed to retrieve a valid secondary texture slot required for baking of secondary replacement textures. Possibly due to it being used by the terrain draw call itself. Skipping baking for all but the AlbedoOpacity replacement texture."));
              continue;
            }
            pass.secondTexture = replacementTextures[ReplacementMaterialTextureType::AlbedoOpacity].targetTexture.getImageView();
          }
        }
      }

      // Bind terrain texture as render target
      {
        const RtxMipmap::Resource& terrainResource = getTerrainTexture(ctx, textureManger, textureType, m_bakingParams.cascadeMapResolution.width,
                            m_bakingParams.cascadeMapResolution.height);
        const Rc<DxvkImageView>& terrainTextureView = terrainResource.views.empty() ? terrainResource.view : terrainResource.views[0];

        if (terrainTextureView == nullptr) {
          if (textureType == ReplacementMaterialTextureType::AlbedoOpacity) {
            ONCE(Logger::err(str::format("[RTX Terrain Baker] Failed to retrieve a terrain texture of type albedo opacity. This texture is required for baking of any replacement texture. Skipping baking of the material for this draw call.")));
            break;
          } else {
            ONCE(Logger::err(str::format("[RTX Terrain Baker] Failed to retrieve a terrain texture of type ", static_cast<uint32_t>(textureType), ". Skipping baking of the texture.")));
            continue;
          }
        }

        // Bind the target terrain texture as render target
        DxvkRenderTargets terrainRt;
        terrainRt.color[0].view = terrainTextureView;
        terrainRt.color[0].layout = VK_IMAGE_LAYOUT_GENERAL;
        ctx->bindRenderTargets(terrainRt);

        m_materialTextures[textureType].markAsBaked();
      }

      // Render into all cascade levels.
      // The levels are tiled left to right top to bottom in the combined render target texture
      for (uint32_t iCascade = 0; iCascade < m_bakingParams.numCascades; iCascade++) {
        if (!levelBakes(iCascade)) {
          continue;
        }

        Vector2i cascade2DIndex;
        cascade2DIndex.y = iCascade / m_bakingParams.cascadeMapSize.x;
        cascade2DIndex.x = iCascade - cascade2DIndex.y * m_bakingParams.cascadeMapSize.x;

        // Set viewport which maps clip space <-1, 1> to screen space <0, resolution>.
        // Accounts for inverted y coordinate in Vulkan
        VkViewport viewport {
          cascade2DIndex.x * float2CascadeLevelResolution.x,
          (cascade2DIndex.y + 1) * float2CascadeLevelResolution.y,
          float2CascadeLevelResolution.x,
          -float2CascadeLevelResolution.y,
          0.f, 1.f
        };

        VkOffset2D cascadeOffset = VkOffset2D {
          static_cast<int>(cascade2DIndex.x * m_bakingParams.cascadeLevelResolution.width),
          static_cast<int>(cascade2DIndex.y * m_bakingParams.cascadeLevelResolution.height) };

        // The scissor keeps the draw to the level's texels that bake in this frame.
        const ground_ratio::Rect wholeLevel { 0, 0, int32_t(m_bakingParams.cascadeLevelResolution.width), int32_t(m_bakingParams.cascadeLevelResolution.height) };
        const std::vector<ground_ratio::Rect>* levelRects = iCascade < m_levels.size() ? &m_levels[iCascade].bakeRects : nullptr;
        const size_t rectCount = levelRects != nullptr ? levelRects->size() : 1;

        // Account for the difference in UV density between the input terrain material and the baked terrain.
        // This part is just pre-multiplying the "multiply by output uv density".  The input UV density is accounted for in `postprocessTextureReadForTerrainBaking`
        float cascadeUvDensity = Material::Properties::displaceInFactor() / std::max(m_bakingParams.cascadeMapResolution.width, m_bakingParams.cascadeMapResolution.height);

        // The neutral height value of the input image and the output map don't match.
        // To account, first subtract the input's neutral value from the pixel,
        // then apply all scale operations, then add the output neutral value.
        pass.index = iCascade;
        pass.viewToProjection = m_bakingParams.bakingCameraOrthoProjection[iCascade];
        pass.preOffset = texturePreOffset;
        pass.scale = textureScale * cascadeUvDensity;
        pass.postOffset = neutralDisplacement;
        for (size_t iRect = 0; iRect < rectCount; ++iRect) {
          const ground_ratio::Rect& rect = levelRects != nullptr ? (*levelRects)[iRect] : wholeLevel;
          VkRect2D scissor = { { cascadeOffset.x + rect.x0, cascadeOffset.y + rect.y0 }, { uint32_t(rect.x1 - rect.x0), uint32_t(rect.y1 - rect.y0) } };
          ctx->setViewports(1, &viewport, &scissor);
          draw(pass);
        }
      }

      if (textureType == ReplacementMaterialTextureType::AlbedoOpacity) {
        bakingResult = true;
      }
    }

    // Restore prev state
    ctx->setViewports(prevViewportCount, prevViewportState.viewports.data(), prevViewportState.scissorRects.data());
    ctx->bindRenderTargets(prevRenderTargets);

    updateMaterialData(ctx);

    return bakingResult;
  }

  void TerrainBaker::updateMaterialData(Rc<RtxContext> ctx) {
    if (m_hasInitializedMaterialDataThisFrame && !m_needsMaterialDataUpdate) {
      return;
    }

    // We're going to use this to create a modified sampler for terrain textures.
    // Terrain textures have only mip 0, so use nearest for mip filtering
    if (!m_terrainSampler.ptr()) {
      Resources& resourceManager = ctx->getResourceManager();
      m_terrainSampler = resourceManager.getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    }
    
    auto createTextureRef = [&](ReplacementMaterialTextureType::Enum textureType) {
      return m_materialTextures[textureType].isBaked()
        ? TextureRef(m_materialTextures[textureType].texture.view)
        : TextureRef();
    };

    // Create a material with the baked material textures
    m_materialData.emplace(OpaqueMaterialData(
      createTextureRef(ReplacementMaterialTextureType::AlbedoOpacity),
      createTextureRef(ReplacementMaterialTextureType::Normal),
      createTextureRef(ReplacementMaterialTextureType::Tangent),
      createTextureRef(ReplacementMaterialTextureType::Height),
      createTextureRef(ReplacementMaterialTextureType::Roughness),
      createTextureRef(ReplacementMaterialTextureType::Metallic),
      createTextureRef(ReplacementMaterialTextureType::Emissive),
      TextureRef(), TextureRef(), TextureRef(), TextureRef(), TextureRef(), // SSS textures
      TextureRef(), // CoatWeightTexture
      TextureRef(), // SpecularOcclusionTexture
      Material::Properties::roughnessAnisotropy(),
      Material::Properties::emissiveIntensity(),
      Vector3(1, 1, 1), // AlbedoConstant - unused since the AlbedoOpacity texture must be always present for baking
      1.f, // OpacityConstant - unused since the AlbedoOpacity texture must be always present for baking
      Material::Properties::roughnessConstant(),
      Material::Properties::metallicConstant(),
      Material::Properties::emissiveColorConstant(),
      Material::Properties::enableEmission(),
      false, // OpaqueMaterial::EnableEmissionAnimatedOnly - baked terrain has no spritesheet
      false, // OpaqueMaterial::SkyLitParticle - terrain is not a particle
      // Setting expected constant values. Baked terrain should not need to have other values for the below material parameters set
      1, 1, 0, /* spriteSheet* */
      false, // LegacyMaterialDefaults::enableThinFilm(),
      false, // LegacyMaterialDefaults::alphaIsThinFilmThickness(),
      0.f,
      false, // Set to false for now, otherwise the baked terrain is not fully opaque - opaqueMaterialDefaults.UseLegacyAlphaState
      false, // OpaqueMaterialDefaults::BlendEnabled,
      BlendType::kAlpha,
      false, // OpaqueMaterialDefaults::InvertedBlend,
      AlphaTestType::kAlways,
      0,//OpaqueMaterialDefaults::AlphaReferenceValue;
      // Using the previous frame's displaceIn/Out because all current frame draw calls are normalized to the previous frame's max.
      m_prevFrameMaxDisplaceIn / Material::Properties::displaceInFactor(),  // OpaqueMaterialDefaults::DisplaceIn
      m_prevFrameMaxDisplaceOut / Material::Properties::displaceInFactor(),  // OpaqueMaterialDefaults::DisplaceOut
      Vector3(),  // OpaqueMaterialDefaults::subsurfaceTransmittanceColor
      0.0f,  // OpaqueMaterialDefaults::subsurfaceMeasurementDistance
      Vector3(),  // OpaqueMaterialDefaults::subsurfaceSingleScatteringAlbedo
      0.0f, // OpaqueMaterialDefaults::subsurfaceVolumetricAnisotropy
      false, // OpaqueMaterialDefaults::subsurfaceDiffusionProfile
      Vector3(),  // OpaqueMaterialDefaults::subsurfaceRadius
      0.0f, // OpaqueMaterialDefaults::subsurfaceRadiusScale
      0.0f, // OpaqueMaterialDefaults::subsurfaceMaxSampleRadius
      // NOTE: The terrain defines it's own sampler, and these are the modes it uses.
      lss::Mdl::Filter::Linear,
      lss::Mdl::WrapMode::Clamp, // U
      lss::Mdl::WrapMode::Clamp,  // V
      true,
      1.f,
      0.4f,
      0.8f,
      0, // RoughnessEncoding - baked roughness is plain roughness
      0.f, // SpecularMetalStrength - off
      Vector3(0.35f, 0.65f, 1.f), // SpecularMetalParams (unused while off)
      Vector3(0.f), // SpecularMetalTint
      Vector3(1.f), // AlbedoTint - none
      0.f, // TextureScrollRate
      0.f, // TextureScrollAngle
      Vector2(1.f), // TextureScale
      Vector2(0.f), // TextureOffset
      0.f, // TextureRotation
      Vector3(0.f), // DielectricSpecular: the standard F0
      false, // DielectricSpecularDirectOnly
      1.f, // SpecularOcclusionConstant: none
      1.f, // SpecularOcclusionStrength
      0, // BsdfModel: the global mode decides
      1.f, // SpecularWeight
      Vector3(1.f), // SpecularColor
      1.5f, // SpecularIor: F0 0.04
      0.f, // DiffuseRoughness: Lambert
      Vector3(1.f), // CoatColor
      1.5f, // CoatIor
      0.f, // CoatDarkening
      0, // CoatWeightTextureChannel
      0.f, // CoatRoughnessRampMin: no ramp
      0.f, // CoatRoughnessRampMax
      0.f, // FuzzWeight: no fuzz
      Vector3(1.f), // FuzzColor
      0.5f, // FuzzRoughness
      1.5f // ThinFilmIor
    ));

    m_hasInitializedMaterialDataThisFrame = true;
    m_needsMaterialDataUpdate = false;
  }

  const RtxMipmap::Resource& TerrainBaker::getTerrainTexture(ReplacementMaterialTextureType::Enum textureType) const {
    return m_materialTextures[textureType].texture;
  }

  const RtxMipmap::Resource& TerrainBaker::getTerrainTexture(
    Rc<DxvkContext> ctx, 
    RtxTextureManager& textureManager, 
    ReplacementMaterialTextureType::Enum textureType, 
    uint32_t width, 
    uint32_t height) {
    VkExtent3D resolution = { width, height, 1 };

    RtxMipmap::Resource& texture = m_materialTextures[static_cast<uint32_t>(textureType)].texture;

    // Recreate the texture
    if (!texture.isValid() ||
        texture.image->info().extent != resolution) {

      // WAR (REMIX-1557) to force release previous terrain texture reference from texture cache since it doesn't do it automatically resulting in a leak
      if (texture.isValid()) {
        TextureRef textureRef = TextureRef(texture.view);
        textureManager.releaseTexture(textureRef);

        if (texture.views.size() > 0) {
          for (Rc<DxvkImageView>& view : texture.views) {
            auto viewRef = TextureRef(view);
            textureManager.releaseTexture(viewRef);
          }
        }
      }

      texture = RtxMipmap::createResource(
        ctx, "baked terrain texture", resolution, getTextureFormat(textureType), VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, getClearColor(textureType), getMipLevels(textureType, resolution));

      m_needsMaterialDataUpdate = true;
      // Cascade image just appeared or changed size, so the cascade set the
      // override OpaqueMaterialData describes is different from any prior frame.
      // SceneManager reads this to keep terrain draws on the dynamic path for
      // this frame and rebuild their cached RtSurfaceMaterial with the new
      // cascade texture indices.
      m_cascadeCompositionChangedThisFrame = true;
    }

    return texture;
  }

  const Rc<DxvkSampler>& TerrainBaker::getTerrainSampler() const {
    return m_terrainSampler;
  }

  const MaterialData* TerrainBaker::getMaterialData() const {
    if (m_materialData.has_value()) {
      return &(*m_materialData);
    }

    return nullptr;
  }

  TerrainArgs TerrainBaker::getTerrainArgs() const {

    TerrainArgs args;

    args.cascadeMapSize = m_bakingParams.cascadeMapSize;
    args.rcpCascadeMapSize.x = 1.f / args.cascadeMapSize.x;
    args.rcpCascadeMapSize.y = 1.f / args.cascadeMapSize.y;

    args.maxCascadeLevel = m_bakingParams.numCascades - 1;
    if (m_materialData.has_value()) {
      args.displaceIn = m_materialData->getOpaqueMaterialData().getDisplaceIn();
    } else {
      args.displaceIn = 0.0f;
    }
    args.lastCascadeScale = m_bakingParams.lastCascadeScale;
    for (uint32_t i = 0; i < 8; i++) {
      const Vector2& even = m_bakingParams.cascadeOffsets[2 * i];
      const Vector2& odd = m_bakingParams.cascadeOffsets[2 * i + 1];
      args.cascadeOffsets[i] = vec4(even.x, even.y, odd.x, odd.y);
    }

    return args;
  }

  void TerrainBaker::showImguiSettings() const {

    constexpr ImGuiSliderFlags sliderFlags = ImGuiSliderFlags_AlwaysClamp;

    {
      RemixGui::Checkbox("Use Terrain Bounding Box", &cascadeMap.useTerrainBBOXObject());
      RemixGui::Checkbox("Clear Terrain Textures Before Terrain Baking", &clearTerrainBeforeBakingObject());
      RemixGui::Checkbox("Rebake Only When the Ground Changes", &bakeOnlyChangedLevelsObject());
      if (bakeOnlyChangedLevels()) {
        RemixGui::Checkbox("Moved Levels Bake Only Their New Edge", &bakeOnlyUncoveredTexelsObject());
        RemixGui::Checkbox("Keep the Baked Height Range and Area While the Camera Turns", &keepBakingBoundsObject());
        RemixGui::DragInt("Most Ground Tiles Baked per Frame (0 = count levels instead)", &maxGroundTilesPerFrameObject(), 0.2f, 0, 1024);
        ImGui::BeginDisabled(maxGroundTilesPerFrame() > 0 && MaterialProbe::enable() && MaterialProbe::bakeGround());
        RemixGui::DragInt("Most Levels Baked per Frame (0 = no limit)", &maxLevelBakesPerFrameObject(), 0.1f, 0, 16);
        ImGui::EndDisabled();
        ImGui::Text("Last frame: %u of %u cascade levels baked, the rest kept, %u ground tiles.", m_levelStats.lastBaked, m_levelStats.lastLevels,
                    m_levelStats.lastTiles);
      }

      if (RemixGui::CollapsingHeader("Material")) {
        ImGui::Indent();

        const bool isPSReplacementSupportEnabled = Material::replacementSupportInPS_fixedFunction() || Material::replacementSupportInPS_programmableShaders();
        ImGui::BeginDisabled(!isPSReplacementSupportEnabled);
        RemixGui::Checkbox("Replacements Support in PS", &Material::replacementSupportInPSObject());
        ImGui::EndDisabled();

        RemixGui::Checkbox("Bake Replacement Materials", &Material::bakeReplacementMaterialsObject());
        RemixGui::Checkbox("Bake Secondary PBR Textures", &Material::bakeSecondaryPBRTexturesObject());
        RemixGui::DragInt("Max Resolution (except for colorOpacity)", &Material::maxResolutionToUseForReplacementMaterialsObject(), 1.f, 1, 16384);

        if (RemixGui::CollapsingHeader("Properties")) {
          ImGui::Indent();

          RemixGui::ColorEdit3("Emissive Color", &Material::Properties::emissiveColorConstantObject());
          RemixGui::Checkbox("Enable Emission", &Material::Properties::enableEmissionObject());
          RemixGui::DragFloat("Emissive Intensity", &Material::Properties::emissiveIntensityObject(), 0.01f, 0.f, FLT_MAX, "%.3f", sliderFlags);
          RemixGui::DragFloat("Roughness", &Material::Properties::roughnessConstantObject(), 0.01f, 0.f, 1.f, "%.3f", sliderFlags);
          RemixGui::DragFloat("Metallic", &Material::Properties::metallicConstantObject(), 0.01f, 0.f, 1.f, "%.3f", sliderFlags);
          RemixGui::DragFloat("Anisotropy", &Material::Properties::roughnessAnisotropyObject(), 0.01f, -1.0f, 1.f, "%.3f", sliderFlags);
          
          ImGui::Text("\nDisplacement Settings");
          RemixGui::DragFloat("Displacement Factor", &Material::Properties::displaceInFactorObject(), 0.01f, 0.01f, 100.f, "%.3f", sliderFlags);
          ImGui::Text("Calculate the lowest safe Displacement Factor for the current \n"
                      "scene.  Mod creators should run this in scenes across the \n"
                      "game, and use the highest returned value.  See Displacement \n"
                      "Factor's tooltip for more info.");
          if (ImGui::Button("Calculate Scene's Optimal Displacement Factor")) {
            m_calculateDisplaceInFactorNextFrame = true;
          }

          ImGui::Unindent();
        }
        ImGui::Unindent();
      }

      if (RemixGui::CollapsingHeader("Cascade Map")) {
        ImGui::Indent();

        RemixGui::DragFloat("Cascade Map's Default Half Width [meters]", &cascadeMap.defaultHalfWidthObject(), 1.f, 0.1f, 10000.f);
        RemixGui::DragFloat("Cascade Map's Default Height [meters]", &cascadeMap.defaultHeightObject(), 1.f, 0.1f, 10000.f);
        RemixGui::DragFloat("First Cascade Level's Half Width [meters]", &cascadeMap.levelHalfWidthObject(), 1.f, 0.1f, 10000.f);

        RemixGui::DragInt("Max Cascade Levels", &cascadeMap.maxLevelsObject(), 1.f, 1, 16);
        RemixGui::DragInt("Texture Resolution Per Cascade Level", &cascadeMap.levelResolutionObject(), 8.f, 1, 32 * 1024);
        RemixGui::Checkbox("Expand Last Cascade Level", &cascadeMap.expandLastCascadeObject());

        if (RemixGui::CollapsingHeader("Statistics")) {
          ImGui::Indent();
        
          ImGui::Text("Cascade Levels: %u", m_bakingParams.numCascades);
          ImGui::Text("Cascade Level Resolution: %u, %u", m_bakingParams.cascadeLevelResolution.width, m_bakingParams.cascadeLevelResolution.height);
          ImGui::Text("Cascade Map Resolution: %u, %u", m_bakingParams.cascadeMapResolution.width, m_bakingParams.cascadeMapResolution.height);
        
          ImGui::Unindent();
        }

        ImGui::Unindent();
      }

      RemixGui::Checkbox("Debug: Disable Baking", &debugDisableBakingObject());
      RemixGui::Checkbox("Debug: Disable Binding", &debugDisableBindingObject());
    }
  }

  void TerrainBaker::calculateTerrainBBOX(const uint32_t currentFrameIndex) {
    m_bakedTerrainBBOX.invalidate();

    // Find the union of all terrain mesh BBOXes
    if (m_terrainMeshBBOXes.size() > 0) {
      for (auto& meshBBOX : m_terrainMeshBBOXes) {
        m_bakedTerrainBBOX.unionWith(meshBBOX.calculateAABBInWorldSpace());
      }
      m_terrainMeshBBOXes.clear();
      m_terrainBBOXFrameIndex = currentFrameIndex;
    }
  }

  void TerrainBaker::onFrameEnd(Rc<DxvkContext> ctx) {
    RtxTextureManager& textureManager = ctx->getCommonObjects()->getTextureManager();
    const uint32_t currentFrameIndex = ctx->getDevice()->getCurrentFrameId();

    if (TerrainBaker::needsTerrainBaking()) {
      // Expects the mesh BBOXes to be calculated by this point
      calculateTerrainBBOX(currentFrameIndex);
    }

    endLevels(currentFrameIndex);
    m_hasInitializedMaterialDataThisFrame = false;
    m_cascadeCompositionChangedThisFrame = false;

    for (BakedTexture& texture : m_materialTextures) {
      texture.onFrameEnd(ctx);
    }
    // A view keeps its image alive, also after the texture streamer replaced the image.
    constexpr uint32_t kFramesToKeepEncodedTexture = 60;
    for (auto it = m_encodedTextures.begin(); it != m_encodedTextures.end();) {
      it = currentFrameIndex - it->second.lastFrame > kFramesToKeepEncodedTexture ? m_encodedTextures.erase(it) : std::next(it);
    }
    // The height map goes with the albedo cascades it belongs to.
    if (!m_materialTextures[ReplacementMaterialTextureType::AlbedoOpacity].texture.isValid()) {
      m_groundHeight = Resources::Resource();
      m_groundMoved = Resources::Resource();
    }

    if (m_calculatingDisplaceInFactor) {
      m_calculatingDisplaceInFactor = false;
      Material::Properties::displaceInFactor.setDeferred(m_calculatedDisplaceInFactor);
    }
    m_calculatingDisplaceInFactor = m_calculateDisplaceInFactorNextFrame;
    m_calculateDisplaceInFactorNextFrame = false;

    m_prevFrameMaxDisplaceIn = m_currFrameMaxDisplaceIn;
    m_currFrameMaxDisplaceIn = 0.f;

    m_prevFrameMaxDisplaceOut = m_currFrameMaxDisplaceOut;
    m_currFrameMaxDisplaceOut = 0.f;

    m_stagingTextureCache.clear();

    logGroundStats(ctx);

    // Destroy material data every frame so as not keep texture references around.
    // Material data gets recreated every frame on baking
    m_materialData.reset();
  }

  void TerrainBaker::prepareSceneData(Rc<RtxContext> ctx) {
    if (TerrainBaker::needsTerrainBaking()) {
      // update the height mipmap
      if (m_materialTextures[ReplacementMaterialTextureType::Height].texture.isValid()) {
        ScopedGpuProfileZone(ctx, "Terrain Height Mip Map");
        RtxMipmap::updateMipmap(ctx, m_materialTextures[ReplacementMaterialTextureType::Height].texture, MipmapMethod::Maximum);
      }
    }
  }

  void TerrainBaker::BakedTexture::onFrameEnd(Rc<DxvkContext> ctx) {

    auto releaseTexture = [&](RtxMipmap::Resource& texture) {
      if (!texture.isValid()) {
        return;
      }

      RtxTextureManager& textureManager = ctx->getCommonObjects()->getTextureManager();

      // WAR (REMIX-1557) to force release terrain texture reference from texture cache since it doesn't do it automatically resulting in a leak
      TextureRef textureRef = TextureRef(texture.view);
      textureManager.releaseTexture(textureRef);
      
      if (texture.views.size() > 0) {
        for (Rc<DxvkImageView>& view : texture.views) {
          auto viewRef = TextureRef(view);
          textureManager.releaseTexture(viewRef);
        }
      }
      texture.reset();
    };

    // Retain textures when baking is disabled as they are not being refreshed and can still be used
    if (!debugDisableBaking()) {
      if (numFramesToRetain > 0) {
        numFramesToRetain--;
      }
    }

    // Release the texture if it has not been baked to recently
    if (numFramesToRetain == 0) {
      releaseTexture(texture);
    }
  }

  void TerrainBaker::updateTextureFormat(const DxvkContextState& dxvkCtxState) {
    DxvkRenderTargets currentRenderTargets = dxvkCtxState.om.renderTargets;

    VkFormat terrainRtColorFormat = currentRenderTargets.color[0].view->image()->info().format;
    VkFormat terrainSrgbColorFormat = TextureUtils::toSRGB(terrainRtColorFormat);

    // RT shaders expect the textures in sRGB format but but as linear targets
    if (terrainRtColorFormat == terrainSrgbColorFormat) {
      ONCE(Logger::warn(str::format("[RTX Terrain Baker] Terrain render target is of sRGB format ", terrainRtColorFormat, ". Instead, it is expected to be of linear format.")));
    }
  }

  void TerrainBaker::clearMaterialTexture(Rc<DxvkContext> ctx, ReplacementMaterialTextureType::Enum textureType) {
    Resources::Resource& texture = m_materialTextures[textureType].texture;

    VkImageSubresourceRange subRange = {};
    subRange.layerCount = 1;
    subRange.levelCount = 1;
    subRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;

    ctx->clearColorImage(texture.image, getClearColor(textureType), subRange);
  }

  TerrainBaker::AxisAlignedBoundingBoxLink::AxisAlignedBoundingBoxLink(const AxisAlignedBoundingBox& objectBounds, const Matrix4& objectToWorld_)
    : aabbObjectSpace(objectBounds)
    , objectToWorld(objectToWorld_) {
  }

  AxisAlignedBoundingBox TerrainBaker::AxisAlignedBoundingBoxLink::calculateAABBInWorldSpace() {
    AxisAlignedBoundingBox aabb;
    aabb.minPos = (objectToWorld * Vector4(aabbObjectSpace.minPos, 1.f)).xyz();
    aabb.maxPos = (objectToWorld * Vector4(aabbObjectSpace.maxPos, 1.f)).xyz();
    return aabb;
  }

  bool TerrainBaker::needsTerrainBaking() {
    return enableBaking() && (RtxOptions::terrainTextures().size() > 0 || (MaterialProbe::enable() && MaterialProbe::bakeGround()));
  }

  void TerrainBaker::onFrameBegin(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState) {
    Resources& resourceManager = ctx->getResourceManager();
    RtxTextureManager& textureManger = ctx->getCommonObjects()->getTextureManager();

    // Force material data update every frame to pick up any material parameter changes
    m_needsMaterialDataUpdate = true;

    updateTextureFormat(dxvkCtxState);
    calculateBakingParameters(ctx, dxvkCtxState);
    decideLevels();

    // Clear terrain textures
    if (clearTerrainBeforeBaking() && !debugDisableBaking()) {
      for (uint32_t i = 0; i < ReplacementMaterialTextureType::Count; i++) {
        if (m_materialTextures[i].texture.isValid()) {
          clearMaterialTexture(ctx, static_cast<ReplacementMaterialTextureType::Enum>(i));
        }
      }
    }
  }

  void TerrainBaker::registerTerrainMesh(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState, const frontend::RasterDrawInfo& info) {
    const uint32_t currentFrameIndex = ctx->getDevice()->getCurrentFrameId();

    // This is the first call in a frame, set up baking state for the new frame
    if (m_bakingParams.frameIndex != currentFrameIndex) {
      onFrameBegin(ctx, dxvkCtxState);
    }

    if (cascadeMap.useTerrainBBOX()) {
      // A ground draw's bounds are those of its captured world positions.
      if (info.groundRatio || info.keepsBakedGround) {
        m_terrainMeshBBOXes.emplace_back(AxisAlignedBoundingBoxLink(AxisAlignedBoundingBox { info.groundMin, info.groundMax }, Matrix4()));
      } else {
        m_terrainMeshBBOXes.emplace_back(AxisAlignedBoundingBoxLink(info.geometry->boundingBox, info.objectToWorld));
      }
    }
  }

  void TerrainBaker::calculateCascadeMapResolution(const Rc<DxvkDevice>& device) {
    // ToDo: switch to using vkGetPhysicalDeviceImageFormatProperties which may allow larger dimensions for a given image config
    const VkPhysicalDeviceLimits& limits = device->adapter()->deviceProperties().limits;
    const uint32_t maxDimension = limits.maxImageDimension2D;

    m_bakingParams.cascadeLevelResolution = VkExtent2D { cascadeMap.levelResolution(), cascadeMap.levelResolution() };

    // Calculate cascade map resolution
    m_bakingParams.cascadeMapResolution.width = m_bakingParams.cascadeMapSize.x * m_bakingParams.cascadeLevelResolution.width;
    m_bakingParams.cascadeMapResolution.height = m_bakingParams.cascadeMapSize.y * m_bakingParams.cascadeLevelResolution.height;

    // Ensure the texture resolution fits within device limits
    if (m_bakingParams.cascadeMapResolution.width > maxDimension || m_bakingParams.cascadeMapResolution.height > maxDimension) {
      const float2 downscale = {
        static_cast<float>(maxDimension) / m_bakingParams.cascadeMapResolution.width,
        static_cast<float>(maxDimension) / m_bakingParams.cascadeMapResolution.height };

      VkExtent2D prevCascadeMapResolution = m_bakingParams.cascadeMapResolution;

      m_bakingParams.cascadeLevelResolution.width = static_cast<uint32_t>(floor(downscale.x * m_bakingParams.cascadeMapResolution.width) / m_bakingParams.cascadeMapSize.x);
      m_bakingParams.cascadeLevelResolution.height = static_cast<uint32_t>(floor(downscale.y * m_bakingParams.cascadeMapResolution.height) / m_bakingParams.cascadeMapSize.y);

      m_bakingParams.cascadeMapResolution.width = m_bakingParams.cascadeLevelResolution.width * m_bakingParams.cascadeMapSize.x;
      m_bakingParams.cascadeMapResolution.height = m_bakingParams.cascadeLevelResolution.height * m_bakingParams.cascadeMapSize.y;

      ONCE(Logger::warn(str::format("[RTX Terrain Baker] Requested terrain cascade map resolution {", prevCascadeMapResolution.width, ", ", prevCascadeMapResolution.height, "} is outside the device limits {", maxDimension, ", ", maxDimension, "}. Reducing the cascade map resolution to {", m_bakingParams.cascadeMapResolution.width, ", ", m_bakingParams.cascadeMapResolution.height, "}.")));
    }
  }

  void TerrainBaker::calculateBakingParameters(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState) {

    SceneManager& sceneManager = ctx->getSceneManager();
    Resources& resourceManager = ctx->getResourceManager();
    const RtCamera& camera = sceneManager.getCamera();
    const uint32_t currentFrameIndex = ctx->getDevice()->getCurrentFrameId();
    const float metersToWorldUnitScale = RtxOptions::getMeterToWorldUnitScale();

    m_bakingParams.frameIndex = currentFrameIndex;

    const bool terrainBBOXIsValid = m_bakedTerrainBBOX.isValid();
    const float epsilon = 0.01f;      // Epsilon to ensure distances are greater or equal

    float terrainHeight =
      terrainBBOXIsValid
      ? SceneManager::worldToSceneOrientedVector(m_bakedTerrainBBOX.maxPos - m_bakedTerrainBBOX.minPos).z
      : metersToWorldUnitScale * cascadeMap.defaultHeight();

    float cameraRelativeTerrainHeight =
      terrainBBOXIsValid
      ? SceneManager::worldToSceneOrientedVector(m_bakedTerrainBBOX.maxPos - camera.getPosition()).z
      : metersToWorldUnitScale * cascadeMap.defaultHeight() / 2; // Assume camera is in the middle of terrain's height span

    // rtx.terrainBaker.keepBakingBounds: the baking camera's top and depth range come from a kept height range that holds
    // this frame's terrain, so they change only when the terrain reaches past it. See documentation/TerrainSystem.md,
    // "Kept baking bounds".
    constexpr double kKeptBoundsSlack = 0.125;
    constexpr uint32_t kKeptBoundsShrinkFrames = 300;
    const bool keepBounds = keepBakingBounds() && bakeOnlyChangedLevels() && terrainBBOXIsValid && terrainHeight >= 0.f;
    if (keepBounds) {
      const double top = SceneManager::worldToSceneOrientedVector(m_bakedTerrainBBOX.maxPos).z;
      level_budget::keepSpan(m_keptHeight, top - terrainHeight, top, kKeptBoundsSlack, kKeptBoundsShrinkFrames);
      cameraRelativeTerrainHeight += float(m_keptHeight.high - top);
      terrainHeight = float(m_keptHeight.high - m_keptHeight.low);
    } else {
      m_keptHeight = level_budget::KeptSpan();
      m_keptReach = level_budget::KeptSpan();
    }

    // Constants set to what makes generally should make sense
    // Offset zFar by zNear to match the baking camera position being offset by it.
    // Offset by 1.f in case terrainHeight is zero (i.e. it's planar)
    const float zNear = 0.01f;
    float zFar = (terrainHeight + 1.f) * (1 + epsilon) + zNear;

    // rtx.terrainBaker.bakeOnlyChangedLevels: the baking camera's height and depth range step on a grid of a sixteenth of
    // the terrain's height (a power of two), so they stay the same while the terrain's bounds and the camera move a
    // little, and the levels keep their placement.
    const bool snap = bakeOnlyChangedLevels();
    const float heightStep = std::exp2(std::ceil(std::log2(std::max(terrainHeight, 1.f) / 16.f)));
    if (snap) {
      zFar = std::ceil(((terrainHeight + 1.f) * (1 + epsilon) + 2.f * heightStep) / heightStep) * heightStep + zNear;
    }

    // Compute the relative half width of the cascade map around the camera
    float cascadeMapHalfWidth = metersToWorldUnitScale * cascadeMap.defaultHalfWidth();
    if (terrainBBOXIsValid) {
      // Add offset for all terrain samples to be within the baked terrain texture
      const float halfTexelOffset = 10;       // ToDo: calculate an exact value

      // Compute bbox relative to the camera
      AxisAlignedBoundingBox cameraRelativeTerrainBBOX = {
        m_bakedTerrainBBOX.minPos - camera.getPosition() - Vector3{ halfTexelOffset },
        m_bakedTerrainBBOX.maxPos - camera.getPosition() + Vector3{ halfTexelOffset }
      };

      // Convert the bbox to scene space
      cameraRelativeTerrainBBOX.minPos = SceneManager::worldToSceneOrientedVector(cameraRelativeTerrainBBOX.minPos);
      cameraRelativeTerrainBBOX.maxPos = SceneManager::worldToSceneOrientedVector(cameraRelativeTerrainBBOX.maxPos);

      // Calculate a half width of a cascade map around camera that covers the terrain's BBOX
      cascadeMapHalfWidth =
        std::max(std::max(std::abs(cameraRelativeTerrainBBOX.maxPos.x), std::abs(cameraRelativeTerrainBBOX.minPos.x)),
                 std::max(std::abs(cameraRelativeTerrainBBOX.maxPos.y), std::abs(cameraRelativeTerrainBBOX.minPos.y)));
      if (keepBounds) {
        level_budget::keepSpan(m_keptReach, 0.0, cascadeMapHalfWidth, kKeptBoundsSlack, kKeptBoundsShrinkFrames);
        cascadeMapHalfWidth = float(m_keptReach.high);
      }
    }

    // Construct a scene oriented view
    Matrix4 sceneView;
    {
      const Vector3 up = SceneManager::getSceneUp();
      const Vector3 forward = SceneManager::getSceneForward();
      const Vector3 right = SceneManager::calculateSceneRight();

      // Set baking camera position just above the terrain
      // Offset by zNear so that zNear doesn't clip the terrain
      // Offset by epsilon so that it doesn't clip top of the terrain
      const Vector3 bakingCameraPosition = cameraRelativeTerrainHeight >= 0.f
        ? camera.getPosition() + (cameraRelativeTerrainHeight * (1 + epsilon) + zNear) * up
        : camera.getPosition() + (cameraRelativeTerrainHeight * (1 - epsilon) - zNear) * up;

      Vector3 translation = Vector3(
        dot(right, -bakingCameraPosition),
        dot(forward, -bakingCameraPosition),
        dot(up, -bakingCameraPosition));

      m_cameraRight = dot(right, camera.getPosition());
      m_cameraForward = dot(forward, camera.getPosition());
      m_snapRight = m_cameraRight;
      m_snapForward = m_cameraForward;
      if (snap) {
        // The view sits on level 0's grid across the up axis, and on the height grid above the terrain's top.
        const float cell = metersToWorldUnitScale * cascadeMap.levelHalfWidth() / 4.f;
        const float centerRight = std::round(m_cameraRight / cell) * cell;
        const float centerForward = std::round(m_cameraForward / cell) * cell;
        const float top = dot(up, camera.getPosition()) + cameraRelativeTerrainHeight;
        const float height = std::ceil((top + epsilon * terrainHeight + zNear) / heightStep) * heightStep;
        translation = Vector3(-centerRight, -centerForward, -height);
        m_snapRight = centerRight;
        m_snapForward = centerForward;
      }

      sceneView[0] = Vector4(right.x, forward.x, up.x, 0.f);
      sceneView[1] = Vector4(right.y, forward.y, up.y, 0.f);
      sceneView[2] = Vector4(right.z, forward.z, up.z, 0.f);
      sceneView[3] = Vector4(translation.x, translation.y, translation.z, 1.f);
    }

    m_bakingParams.sceneView = sceneView;
    m_bakingParams.inverseSceneView = inverse(sceneView);

    // Number of cascades required to cover the whole bbox
    const uint32_t numRequiredCascades = 
      1 + static_cast<uint32_t>(ceil(log2(std::max(1.f, cascadeMapHalfWidth / (metersToWorldUnitScale * cascadeMap.levelHalfWidth())))));

    // Number of cascades actually used
    m_bakingParams.numCascades = std::min(cascadeMap.maxLevels(), numRequiredCascades);

    // If there isn't enough cascades to cover the terrain radius, expand the last cascade to cover the cascade map's span
    const bool isLastCascadeExpanded = m_bakingParams.numCascades != numRequiredCascades;
    m_bakingParams.lastCascadeScale = 1.f;

    m_bakingParams.cascadeMapSize.x = static_cast<uint32_t>(ceilf(sqrtf(static_cast<float>(m_bakingParams.numCascades))));
    m_bakingParams.cascadeMapSize.y = static_cast<uint32_t>(ceilf(static_cast<float>(m_bakingParams.numCascades) / m_bakingParams.cascadeMapSize.x));

    m_bakingParams.bakingCameraOrthoProjection.resize(m_bakingParams.numCascades);

    // Calculate cascade map resolution
    calculateCascadeMapResolution(ctx->getDevice());

    const float2 float2CascadeLevelResolution = float2 {
      static_cast<float>(m_bakingParams.cascadeLevelResolution.width),
      static_cast<float>(m_bakingParams.cascadeLevelResolution.height)
    };

    // Calculate params for each cascade level.
    // The levels are tiled left to right top to bottom in the combined render target texture
    for (uint32_t iCascade = 0; iCascade < m_bakingParams.numCascades; iCascade++) {

      Vector2i cascade2DIndex;
      cascade2DIndex.y = iCascade / m_bakingParams.cascadeMapSize.x;
      cascade2DIndex.x = iCascade - cascade2DIndex.y * m_bakingParams.cascadeMapSize.x;

      // Set viewport which maps clip space <-1, 1> to screen space <0, resolution>.
      // Accounts for inverted y coordinate in Vulkan
      VkViewport viewport = VkViewport {
        cascade2DIndex.x * float2CascadeLevelResolution.x,
        (cascade2DIndex.y + 1) * float2CascadeLevelResolution.y,
        float2CascadeLevelResolution.x,
        -float2CascadeLevelResolution.y,
        0.f, 1.f
      };

      VkOffset2D cascadeOffset = VkOffset2D {
        static_cast<int>(cascade2DIndex.x * m_bakingParams.cascadeLevelResolution.width),
        static_cast<int>(cascade2DIndex.y * m_bakingParams.cascadeLevelResolution.height) };

      // Set scissor window which clips the screen space
      VkRect2D scissor = VkRect2D { cascadeOffset, m_bakingParams.cascadeLevelResolution };

      // Half width of the cascade level
      float halfWidth = metersToWorldUnitScale * cascadeMap.levelHalfWidth() * pow(2, iCascade);

      // Expand the last cascade level if necessary
      const bool isLastCascade = iCascade == m_bakingParams.numCascades - 1;
      if (isLastCascade && isLastCascadeExpanded && cascadeMap.expandLastCascade()) {
        // Note: 1st cascade is naturally expanded by matching the projection to the expanded range, rather than applying 
        // expansion scale if it is to be expanded. But for pedantic purposes we set the scale to 1 here anyway
        m_bakingParams.lastCascadeScale = iCascade > 0 ? cascadeMapHalfWidth / halfWidth : 1.f;
        halfWidth = cascadeMapHalfWidth;
      }

      // rtx.terrainBaker.bakeOnlyChangedLevels: each level's center snaps to a grid of an eighth of its width, and an
      // expanded last level's half width to a quarter of its own, so a level's placement changes only once the camera
      // crossed a cell. The offset is from level 0's center, in the view.
      Vector2 levelOffset { 0.f, 0.f };
      if (snap) {
        if (isLastCascade && isLastCascadeExpanded && cascadeMap.expandLastCascade() && iCascade > 0) {
          const float nominal = metersToWorldUnitScale * cascadeMap.levelHalfWidth() * float(pow(2, iCascade));
          const float quarter = nominal / 4.f;
          halfWidth = std::ceil((cascadeMapHalfWidth + quarter) / quarter) * quarter;
          m_bakingParams.lastCascadeScale = halfWidth / nominal;
        }
        const float cell = halfWidth / 4.f;
        const float centerRight = std::round(m_cameraRight / cell) * cell;
        const float centerForward = std::round(m_cameraForward / cell) * cell;
        levelOffset = iCascade == 0 ? Vector2 { 0.f, 0.f } : Vector2 { centerRight - m_snapRight, centerForward - m_snapForward };
      }
      if (iCascade == 0) {
        m_levelZeroHalfWidth = halfWidth;
      }
      if (iCascade < m_bakingParams.levelPlaces.size()) {
        m_bakingParams.levelPlaces[iCascade] = { double(m_snapRight) + levelOffset.x, double(m_snapForward) + levelOffset.y, halfWidth };
      }
      if (iCascade < m_bakingParams.levelFrames.size()) {
        const struct {
          float halfWidth;
          uint32_t resolution[2];
          uint32_t layout[3];
        } frame { halfWidth,
                  { m_bakingParams.cascadeLevelResolution.width, m_bakingParams.cascadeLevelResolution.height },
                  { m_bakingParams.cascadeMapSize.x, m_bakingParams.cascadeMapSize.y, m_bakingParams.numCascades } };
        m_bakingParams.levelFrames[iCascade] = XXH3_64bits(&frame, sizeof(frame));
      }
      m_bakingParams.cascadeOffsets[iCascade] = Vector2 { 0.5f * levelOffset.x / m_levelZeroHalfWidth,
                                                          -0.5f * levelOffset.y / m_levelZeroHalfWidth };

      // Setup orthographic projection top-down that maps <-halfWidth, halfWidth> around the level's center to <0, 1> in
      // clip space
      float4x4 newProjection;
      newProjection.SetupByOrthoProjection(-halfWidth + levelOffset.x, halfWidth + levelOffset.x,
                                           -halfWidth + levelOffset.y, halfWidth + levelOffset.y, zNear, zFar);
      m_bakingParams.bakingCameraOrthoProjection[iCascade] = toMatrix4(newProjection);

      if (iCascade == 0) {
        // Convert from clip space <-1, 1> to <0, 1> and flip y coordinate for Vulkan
        const Matrix4 textureOffset = Matrix4(Vector4(.5f, 0, 0, 0),
                                              Vector4(0, -.5f, 0, 0),
                                              Vector4(0, 0, 1, 0),
                                              Vector4(.5f, .5f, 0, 1));

        m_bakingParams.viewToCascade0TextureSpace = textureOffset * m_bakingParams.bakingCameraOrthoProjection[iCascade] * sceneView * camera.getViewToWorld();
      }
    }
  }
}
