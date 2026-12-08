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
#include <rtx_shaders/spec_gloss_repack.h>
#include "dxvk_scoped_annotation.h"

#include "rtx_context.h"
#include "rtx_options.h"

#include "rtx/pass/image_utils/cube_to_latlong.h"
#include "rtx/pass/image_utils/glow_mask.h"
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
}
