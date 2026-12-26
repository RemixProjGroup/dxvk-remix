/*
* Copyright (c) 2022, NVIDIA CORPORATION. All rights reserved.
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
#include "rtx_image_utils.h"
#include "dxvk_device.h"
#include "rtx_render/rtx_shader_manager.h"

#include <rtx_shaders/cube_to_latlong.h>
#include <rtx_shaders/glow_mask.h>
#include <rtx_shaders/emission_product.h>
#include <rtx_shaders/normal_map_flip.h>
#include <rtx_shaders/water_ripples.h>
#include <rtx_shaders/spec_gloss_repack.h>
#include "dxvk_scoped_annotation.h"

#include "rtx_context.h"
#include "rtx_options.h"

#include "rtx/pass/image_utils/cube_to_latlong.h"
#include "rtx/pass/image_utils/emission_product.h"
#include "rtx/pass/image_utils/glow_mask.h"
#include "rtx/pass/image_utils/normal_map_flip.h"
#include "rtx/pass/image_utils/water_ripples.h"
#include "rtx/pass/image_utils/spec_gloss_repack.h"

namespace dxvk {

  // Defined within an unnamed namespace to ensure unique definition across binary
  namespace {
    class CubeToLatLongShader : public ManagedShader {
      SHADER_SOURCE(CubeToLatLongShader, VK_SHADER_STAGE_COMPUTE_BIT, cube_to_latlong)

      PUSH_CONSTANTS(CubeToLatLongArgs)

      BEGIN_PARAMETER()
        SAMPLERCUBE(CUBE_TO_LATLONG_INPUT)
        RW_TEXTURE2D(CUBE_TO_LATLONG_OUTPUT)
      END_PARAMETER()

      inline static VkExtent3D groupSize = VkExtent3D{ 32, 32, 1 };
    };

    PREWARM_SHADER_PIPELINE(CubeToLatLongShader);

    class GlowMaskShader : public ManagedShader {
      SHADER_SOURCE(GlowMaskShader, VK_SHADER_STAGE_COMPUTE_BIT, glow_mask)

      PUSH_CONSTANTS(GlowMaskArgs)

      BEGIN_PARAMETER()
        SAMPLER2D(GLOW_MASK_INPUT)
        RW_TEXTURE2D(GLOW_MASK_OUTPUT)
      END_PARAMETER()

      inline static VkExtent3D groupSize = VkExtent3D{ 16, 16, 1 };
    };

    class SpecGlossRepackShader : public ManagedShader {
      SHADER_SOURCE(SpecGlossRepackShader, VK_SHADER_STAGE_COMPUTE_BIT, spec_gloss_repack)

      PUSH_CONSTANTS(SpecGlossRepackArgs)

      BEGIN_PARAMETER()
        SAMPLER2D(SPEC_GLOSS_REPACK_INPUT)
        RW_TEXTURE2D(SPEC_GLOSS_REPACK_OUTPUT)
      END_PARAMETER()

      inline static VkExtent3D groupSize = VkExtent3D{ 16, 16, 1 };
    };

    class EmissionProductShader : public ManagedShader {
      SHADER_SOURCE(EmissionProductShader, VK_SHADER_STAGE_COMPUTE_BIT, emission_product)

      PUSH_CONSTANTS(EmissionProductArgs)

      BEGIN_PARAMETER()
        SAMPLER2D(EMISSION_PRODUCT_MAP)
        SAMPLER2D(EMISSION_PRODUCT_COLOUR)
        RW_TEXTURE2D(EMISSION_PRODUCT_OUTPUT)
      END_PARAMETER()

      inline static VkExtent3D groupSize = VkExtent3D{ 16, 16, 1 };
    };

    class NormalMapFlipShader : public ManagedShader {
      SHADER_SOURCE(NormalMapFlipShader, VK_SHADER_STAGE_COMPUTE_BIT, normal_map_flip)

      PUSH_CONSTANTS(NormalMapFlipArgs)

      BEGIN_PARAMETER()
        SAMPLER2D(NORMAL_MAP_FLIP_INPUT)
        RW_TEXTURE2D(NORMAL_MAP_FLIP_OUTPUT)
      END_PARAMETER()

      inline static VkExtent3D groupSize = VkExtent3D{ 16, 16, 1 };
    };

    class WaterRipplesShader : public ManagedShader {
      SHADER_SOURCE(WaterRipplesShader, VK_SHADER_STAGE_COMPUTE_BIT, water_ripples)

      PUSH_CONSTANTS(WaterRipplesArgs)

      BEGIN_PARAMETER()
        SAMPLER2D(WATER_RIPPLES_INPUT)
        RW_TEXTURE2D(WATER_RIPPLES_OUTPUT)
      END_PARAMETER()

      inline static VkExtent3D groupSize = VkExtent3D{ 8, 8, 1 };
    };
  }

  RtxImageUtils::RtxImageUtils(DxvkDevice* pDevice) {
  }

  void RtxImageUtils::cubemapToLatLong(Rc<DxvkContext>& ctx, Rc<DxvkImageView>& cube,
                                       Rc<DxvkImageView>& latlong,
                                       LatLongTransform transform) const {
    auto latlongExt = latlong->image()->info().extent;

    CubeToLatLongArgs cb;
    cb.extent = uint2(latlongExt.width, latlongExt.height);
    cb.scale = float2(2.f * kPi / static_cast<float>(latlongExt.width),
                      kPi / static_cast<float>(latlongExt.height));
    cb.transform = static_cast<::LatLongTransform>(transform);

    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
    ctx->pushConstants(0, sizeof(CubeToLatLongArgs), &cb);

    auto linearSampler = ctx->getCommonObjects()->getResources().getSampler(VK_FILTER_LINEAR,
      VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

    ctx->bindResourceView(CUBE_TO_LATLONG_INPUT, cube, nullptr);
    ctx->bindResourceSampler(CUBE_TO_LATLONG_INPUT, linearSampler);

    ctx->bindResourceView(CUBE_TO_LATLONG_OUTPUT, latlong, nullptr);

    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, CubeToLatLongShader::getShader());

    auto workgroups = util::computeBlockCount(latlongExt,
                                              CubeToLatLongShader::groupSize);
    ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
  }

  void RtxImageUtils::glowMask(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source, const Rc<DxvkImageView>& glow,
                               const GlowShape& shape) const {
    const VkExtent3D extent = glow->image()->info().extent;

    GlowMaskArgs cb;
    cb.extent = uint2(extent.width, extent.height);
    cb.threshold = shape.threshold;
    cb.softness = shape.softness;
    cb.exponent = shape.exponent;
    cb.warmth = shape.warmth;
    cb.normalize = shape.normalize;

    // The peak is measured on the first mip at most 64 texels wide and high. A view without such a mip is sampled on
    // a grid of at most 64 by 64 texels, so every workgroup's share of the measurement stays small.
    const uint32_t numLevels = std::max(source->info().numLevels, 1u);
    uint32_t peakLevel = 0;
    while (peakLevel + 1 < numLevels && std::max(extent.width >> peakLevel, extent.height >> peakLevel) > 64) {
      ++peakLevel;
    }
    cb.peakLevel = peakLevel;
    cb.peakExtent = uint2(std::clamp(extent.width >> peakLevel, 1u, 64u), std::clamp(extent.height >> peakLevel, 1u, 64u));

    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
    ctx->pushConstants(0, sizeof(GlowMaskArgs), &cb);

    auto linearSampler = ctx->getCommonObjects()->getResources().getSampler(VK_FILTER_LINEAR,
      VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    ctx->bindResourceView(GLOW_MASK_INPUT, source, nullptr);
    ctx->bindResourceSampler(GLOW_MASK_INPUT, linearSampler);
    ctx->bindResourceView(GLOW_MASK_OUTPUT, glow, nullptr);
    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, GlowMaskShader::getShader());

    const VkExtent3D workgroups = util::computeBlockCount(extent, GlowMaskShader::groupSize);
    ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
  }

  void RtxImageUtils::specGlossRepack(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source,
                                      const Rc<DxvkImageView>& repacked) const {
    const VkExtent3D extent = repacked->image()->info().extent;

    SpecGlossRepackArgs cb;
    cb.extent = uint2(extent.width, extent.height);

    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
    ctx->pushConstants(0, sizeof(SpecGlossRepackArgs), &cb);

    auto pointSampler = ctx->getCommonObjects()->getResources().getSampler(VK_FILTER_NEAREST,
      VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    ctx->bindResourceView(SPEC_GLOSS_REPACK_INPUT, source, nullptr);
    ctx->bindResourceSampler(SPEC_GLOSS_REPACK_INPUT, pointSampler);
    ctx->bindResourceView(SPEC_GLOSS_REPACK_OUTPUT, repacked, nullptr);
    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, SpecGlossRepackShader::getShader());

    const VkExtent3D workgroups = util::computeBlockCount(extent, SpecGlossRepackShader::groupSize);
    ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
  }

  void RtxImageUtils::flipNormalMap(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source,
                                    const std::vector<Rc<DxvkImageView>>& flipped, bool flipX, bool flipY) const {
    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
    auto pointSampler = ctx->getCommonObjects()->getResources().getSampler(VK_FILTER_NEAREST,
      VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    ctx->bindResourceView(NORMAL_MAP_FLIP_INPUT, source, nullptr);
    ctx->bindResourceSampler(NORMAL_MAP_FLIP_INPUT, pointSampler);
    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, NormalMapFlipShader::getShader());

    for (uint32_t level = 0; level < flipped.size(); ++level) {
      const VkExtent3D extent = flipped[level]->image()->mipLevelExtent(level);

      NormalMapFlipArgs cb;
      cb.extent = uint2(extent.width, extent.height);
      cb.level = level;
      cb.flips = (flipX ? 1u : 0u) | (flipY ? 2u : 0u);
      ctx->pushConstants(0, sizeof(NormalMapFlipArgs), &cb);
      ctx->bindResourceView(NORMAL_MAP_FLIP_OUTPUT, flipped[level], nullptr);

      const VkExtent3D workgroups = util::computeBlockCount(extent, NormalMapFlipShader::groupSize);
      ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
    }
  }

  void RtxImageUtils::multiplyEmission(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& map, const Rc<DxvkImageView>& colour,
                                       const Vector3& tint, const std::vector<Rc<DxvkImageView>>& product) const {
    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
    auto linearSampler = ctx->getCommonObjects()->getResources().getSampler(VK_FILTER_LINEAR,
      VK_SAMPLER_MIPMAP_MODE_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT);
    // Without a map the shader does not read it, and the binding still needs a view.
    ctx->bindResourceView(EMISSION_PRODUCT_MAP, map != nullptr ? map : colour, nullptr);
    ctx->bindResourceSampler(EMISSION_PRODUCT_MAP, linearSampler);
    ctx->bindResourceView(EMISSION_PRODUCT_COLOUR, colour, nullptr);
    ctx->bindResourceSampler(EMISSION_PRODUCT_COLOUR, linearSampler);
    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, EmissionProductShader::getShader());

    const auto isSrgb = [](const Rc<DxvkImageView>& view) {
      return imageFormatInfo(view->info().format)->flags.test(DxvkFormatFlag::ColorSpaceSrgb);
    };
    const VkExtent3D colourExtent = colour->mipLevelExtent(0);
    const VkExtent3D mapExtent = map != nullptr ? map->mipLevelExtent(0) : colourExtent;
    const auto levelFor = [](const VkExtent3D& source, const VkExtent3D& target) {
      return std::log2(std::max(1.f, std::max(float(source.width) / float(target.width), float(source.height) / float(target.height))));
    };

    for (uint32_t level = 0; level < product.size(); ++level) {
      const VkExtent3D extent = product[level]->image()->mipLevelExtent(level);

      EmissionProductArgs cb;
      cb.extent = uint2(extent.width, extent.height);
      cb.mapLevel = levelFor(mapExtent, extent);
      cb.colourLevel = levelFor(colourExtent, extent);
      cb.mapIsLinear = map != nullptr && isSrgb(map);
      cb.colourIsLinear = isSrgb(colour);
      cb.tint = float3(tint.x, tint.y, tint.z);
      cb.hasMap = map != nullptr;
      ctx->pushConstants(0, sizeof(EmissionProductArgs), &cb);
      ctx->bindResourceView(EMISSION_PRODUCT_OUTPUT, product[level], nullptr);

      const VkExtent3D workgroups = util::computeBlockCount(extent, EmissionProductShader::groupSize);
      ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
    }
  }

  void RtxImageUtils::encodeWaterRipples(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source,
                                         const std::vector<Rc<DxvkImageView>>& ripples, float strength) const {
    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);
    auto pointSampler = ctx->getCommonObjects()->getResources().getSampler(VK_FILTER_NEAREST,
      VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    ctx->bindResourceView(WATER_RIPPLES_INPUT, source, nullptr);
    ctx->bindResourceSampler(WATER_RIPPLES_INPUT, pointSampler);
    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, WaterRipplesShader::getShader());
    const VkExtent3D sourceExtent = source->mipLevelExtent(0);

    for (uint32_t level = 0; level < ripples.size(); ++level) {
      const VkExtent3D extent = ripples[level]->image()->mipLevelExtent(level);

      WaterRipplesArgs cb;
      cb.extent = uint2(extent.width, extent.height);
      cb.sourceExtent = uint2(sourceExtent.width, sourceExtent.height);
      cb.footprint = 1u << level;
      cb.strength = strength;
      ctx->pushConstants(0, sizeof(WaterRipplesArgs), &cb);
      ctx->bindResourceView(WATER_RIPPLES_OUTPUT, ripples[level], nullptr);

      const VkExtent3D workgroups = util::computeBlockCount(extent, WaterRipplesShader::groupSize);
      ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
    }
  }
}
