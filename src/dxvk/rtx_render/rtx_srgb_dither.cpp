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
#include "rtx_srgb_dither.h"
#include "rtx_context.h"
#include "rtx_tone_mapping.h"
#include "dxvk_device.h"
#include "dxvk_scoped_annotation.h"
#include "rtx_render/rtx_shader_manager.h"
#include "rtx/pass/srgb_dither/srgb_dither.h"
#include "rtx/pass/tonemap/tonemapping.h"
#include "rtx_imgui.h"

#include <rtx_shaders/srgb_dither.h>

namespace dxvk {
  namespace {
    class SRGBDitherShader : public ManagedShader {
      SHADER_SOURCE(SRGBDitherShader, VK_SHADER_STAGE_COMPUTE_BIT, srgb_dither)

      PUSH_CONSTANTS(SRGBDitherArgs)

      BEGIN_PARAMETER()
        TEXTURE2DARRAY(SRGB_DITHER_BLUE_NOISE_TEXTURE_INPUT)
        RW_TEXTURE2D(SRGB_DITHER_COLOR_INPUT_OUTPUT)
        CONSTANT_BUFFER(SRGB_DITHER_INVERSE_RAMP_INPUT)
      END_PARAMETER()
    };
    PREWARM_SHADER_PIPELINE(SRGBDitherShader);
  }

  DxvkSRGBDither::DxvkSRGBDither(DxvkDevice* device)
    : CommonDeviceObject(device) { }

  void DxvkSRGBDither::showImguiSettings() {
    RemixGui::Combo("Dither Mode", &ditherModeObject(), "Disabled\0Spatial\0Spatial + Temporal\0");
    RemixGui::Checkbox("Keep the Game's Gamma Ramp Off the Ray Traced Picture", &undoGameGammaRampObject());
  }

  void DxvkSRGBDither::setGameGammaRamp(uint32_t cpCount, const DxvkGammaCp* cpData) {
    std::vector<InverseGammaRampEntry> inverse = invertGammaRamp(cpCount, cpData);
    std::lock_guard<dxvk::mutex> lock(m_rampMutex);
    m_inverseRamp = std::move(inverse);
    ++m_rampVersion;
  }

  void DxvkSRGBDither::dispatch(
    Rc<RtxContext> ctx,
    const Resources::RaytracingOutput& rtOutput,
    bool performSRGBConversion) {

    ScopedGpuProfileZone(ctx, "sRGB + Dither");

    ctx->setPushConstantBank(DxvkPushConstantBank::RTX);

    const Resources::Resource& inoutColorBuffer = rtOutput.m_finalOutput.resource(Resources::AccessType::ReadWrite);

    const VkExtent3D workgroups = util::computeBlockCount(inoutColorBuffer.view->imageInfo().extent, VkExtent3D{ 16, 16, 1 });

    SRGBDitherArgs pushArgs = {};
    pushArgs.performSRGBConversion = performSRGBConversion;
    switch (ditherMode()) {
    case DitherMode::None: pushArgs.ditherMode = ditherModeNone; break;
    case DitherMode::Spatial: pushArgs.ditherMode = ditherModeSpatialOnly; break;
    case DitherMode::SpatialTemporal: pushArgs.ditherMode = ditherModeSpatialTemporal; break;
    }
    pushArgs.frameIndex = RtxOptions::rngSeedWithFrameIndex() ? ctx->getDevice()->getCurrentFrameId() : 0;
    pushArgs.hdrOutput = DxvkToneMapping::hdrOutputActive() ? 1u : 0u;
    pushArgs.hdrSceneScale = DxvkToneMapping::hdrOutputActive() ? DxvkToneMapping::hdrSceneToBackBufferScale() : 1.0f;

    if (m_inverseRampBuffer == nullptr) {
      DxvkBufferCreateInfo info = {};
      info.size = sizeof(SRGBDitherInverseRamp);
      info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT;
      m_inverseRampBuffer = ctx->getDevice()->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Inverse Gamma Ramp Constant Buffer");
    }
    // Without the sRGB conversion the image is not the one the ramp is applied to, and the HDR present ignores the ramp.
    if (undoGameGammaRamp() && performSRGBConversion && !DxvkToneMapping::hdrOutputActive()) {
      static_assert(sizeof(SRGBDitherInverseRamp) == sizeof(InverseGammaRampEntry) * kInverseGammaRampSize);
      std::lock_guard<dxvk::mutex> lock(m_rampMutex);
      pushArgs.undoGammaRamp = m_inverseRamp.empty() ? 0u : 1u;
      if (!m_inverseRamp.empty() && m_uploadedRampVersion != m_rampVersion) {
        ctx->writeToBuffer(m_inverseRampBuffer, 0, sizeof(SRGBDitherInverseRamp), m_inverseRamp.data());
        m_uploadedRampVersion = m_rampVersion;
      }
    }

    ctx->bindResourceBuffer(SRGB_DITHER_INVERSE_RAMP_INPUT, DxvkBufferSlice(m_inverseRampBuffer));
    ctx->bindResourceView(SRGB_DITHER_BLUE_NOISE_TEXTURE_INPUT, ctx->getResourceManager().getBlueNoiseTexture(ctx), nullptr);
    ctx->bindResourceView(SRGB_DITHER_COLOR_INPUT_OUTPUT, inoutColorBuffer.view, nullptr);

    ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, SRGBDitherShader::getShader());
    ctx->pushConstants(0, sizeof(pushArgs), &pushArgs);
    ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
  }
}
