/*
* Copyright (c) 2021-2026, NVIDIA CORPORATION. All rights reserved.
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
#include "rtx_pre_exposure.h"
#include "rtx_composite.h"
#include "dxvk_device.h"
#include "rtx/pass/composite/composite_binding_indices.h"
#include "rtx/pass/composite/composite_args.h"
#include "rtx/pass/raytrace_args.h"
#include "rtx/utility/debug_view_indices.h"
#include "rtx_shader_manager.h"
#include <dxvk_scoped_annotation.h>
#include "rtx_imgui.h"
#include "rtx_context.h"
#include "rtx_options.h"
#include "rtx_ray_reconstruction.h"
#include "rtx_restir_gi_rayquery.h"
#include "rtx_debug_view.h"
#include "rtx_numos.h"
#include "rtx_game_sky_light.h"
#include "rtx_sparse_rendering.h"

#include "../util/util_global_time.h"

#include <rtx_shaders/composite.h>
#include <rtx_shaders/composite_sky_provider.h>
#include <rtx_shaders/composite_sky_provider_haze_check.h>
#include <rtx_shaders/composite_sky_provider_haze_v3.h>
#include <rtx_shaders/composite_alpha_blend.h>
#include "rtx_texture_manager.h"

namespace dxvk {

  // Defined within an unnamed namespace to ensure unique definition across binary
  namespace {

    class CompositeAlphaBlendShader : public ManagedShader {
      SHADER_SOURCE(CompositeAlphaBlendShader, VK_SHADER_STAGE_COMPUTE_BIT, composite_alpha_blend)

      BEGIN_PARAMETER()
        RW_TEXTURE2D_READONLY(COMPOSITE_SHARED_FLAGS_INPUT)
        TEXTURE2D(COMPOSITE_SHARED_RADIANCE_RG_INPUT)
        TEXTURE2D(COMPOSITE_SHARED_RADIANCE_B_INPUT)
        RW_TEXTURE2D_READONLY(COMPOSITE_PRIMARY_ATTENUATION_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_SPECULAR_ALBEDO_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_LINEAR_VIEW_Z_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_VIRTUAL_WORLD_SHADING_NORMAL_INPUT)
        RW_TEXTURE2D_READONLY(COMPOSITE_SECONDARY_ATTENUATION_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_ALBEDO_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_SPECULAR_ALBEDO_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_DIRECT_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_DIRECT_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_INDIRECT_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_INDIRECT_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_COMBINED_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_COMBINED_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT)
        CONSTANT_BUFFER(COMPOSITE_CONSTANTS_INPUT)
        TEXTURE2D(COMPOSITE_BSDF_FACTOR_INPUT)
        TEXTURE2D(COMPOSITE_BSDF_FACTOR2_INPUT)
        SAMPLER3D(COMPOSITE_VOLUME_FILTERED_RADIANCE_AGE_INPUT)
        SAMPLER3D(COMPOSITE_VOLUME_FILTERED_RADIANCE_Y_INPUT)
        SAMPLER3D(COMPOSITE_VOLUME_FILTERED_RADIANCE_CO_CG_INPUT)
        TEXTURE2D(COMPOSITE_ALPHA_GBUFFER_INPUT)
        TEXTURE2D(COMPOSITE_ACTIVE_PIXEL_MASK_INPUT)
        TEXTURE2D(COMPOSITE_ACTIVE_LOCAL_PIXEL_COORDS_INPUT)
        TEXTURE2D(COMPOSITE_PIXEL_SAMPLING_RATE_INPUT)
        TEXTURE2DARRAY(COMPOSITE_BLUE_NOISE_TEXTURE)
        SAMPLER3D(COMPOSITE_VALUE_NOISE_SAMPLER)

        RW_TEXTURE2D(COMPOSITE_PRIMARY_ALBEDO_INPUT_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_ACCUMULATED_FINAL_OUTPUT_INPUT_OUTPUT)

        RW_TEXTURE2D(COMPOSITE_FINAL_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_LAST_FINAL_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_ALPHA_BLEND_RADIANCE_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_DEBUG_VIEW_OUTPUT)
      END_PARAMETER()
    };

    PREWARM_SHADER_PIPELINE(CompositeAlphaBlendShader);

    class CompositeShader : public ManagedShader {
      SHADER_SOURCE(CompositeShader, VK_SHADER_STAGE_COMPUTE_BIT, composite)

      BEGIN_PARAMETER()
        RW_TEXTURE2D_READONLY(COMPOSITE_SHARED_FLAGS_INPUT)
        TEXTURE2D(COMPOSITE_SHARED_RADIANCE_RG_INPUT)
        TEXTURE2D(COMPOSITE_SHARED_RADIANCE_B_INPUT)
        RW_TEXTURE2D_READONLY(COMPOSITE_PRIMARY_ATTENUATION_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_SPECULAR_ALBEDO_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_LINEAR_VIEW_Z_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_VIRTUAL_WORLD_SHADING_NORMAL_INPUT)
        RW_TEXTURE2D_READONLY(COMPOSITE_SECONDARY_ATTENUATION_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_ALBEDO_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_SPECULAR_ALBEDO_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_DIRECT_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_DIRECT_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_INDIRECT_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_PRIMARY_INDIRECT_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_COMBINED_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_COMBINED_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT)
        CONSTANT_BUFFER(COMPOSITE_CONSTANTS_INPUT)
        TEXTURE2D(COMPOSITE_BSDF_FACTOR_INPUT)
        TEXTURE2D(COMPOSITE_BSDF_FACTOR2_INPUT)
        TEXTURE2D(COMPOSITE_PIXEL_SAMPLING_RATE_INPUT)
        SAMPLER3D(COMPOSITE_VOLUME_FILTERED_RADIANCE_AGE_INPUT)
        SAMPLER3D(COMPOSITE_VOLUME_FILTERED_RADIANCE_Y_INPUT)
        SAMPLER3D(COMPOSITE_VOLUME_FILTERED_RADIANCE_CO_CG_INPUT)
        TEXTURE2D(COMPOSITE_ALPHA_GBUFFER_INPUT)
        TEXTURE2D(COMPOSITE_ACTIVE_PIXEL_MASK_INPUT)
        TEXTURE2D(COMPOSITE_ACTIVE_LOCAL_PIXEL_COORDS_INPUT)
        TEXTURE2DARRAY(COMPOSITE_BLUE_NOISE_TEXTURE)
        SAMPLER3D(COMPOSITE_VALUE_NOISE_SAMPLER)
        SAMPLER2D(COMPOSITE_SKY_LIGHT_TEXTURE)
        TEXTURE2D(COMPOSITE_ATMOSPHERE_FOREGROUND_INPUT)
        TEXTURE2D(COMPOSITE_SECONDARY_HIT_DISTANCE_INPUT)
        // Sky provider (NUMOS): cloud composite and aerial perspective.
        CONSTANT_BUFFER(COMPOSITE_SKY_ARGS)
        TEXTURE2D(COMPOSITE_SKY_CLOUD_RENDER_INPUT)
        TEXTURE2D(COMPOSITE_SKY_CLOUD_DEPTH_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_NEAR_SCATTER_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_SCATTER_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_TRANSMITTANCE_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FROXEL_AUX_INPUT)
        TEXTURE2D(COMPOSITE_SKY_AP_TILE_DEPTH_INPUT)
        TEXTURE2D(COMPOSITE_SKY_HAZE_REFERENCE_INPUT)
        TEXTURE2DARRAY(COMPOSITE_SKY_HAZE_SHAPING_ATLAS_INPUT)
        SAMPLER(COMPOSITE_SKY_HAZE_SHAPING_SAMPLER)
        TEXTURE3D(COMPOSITE_SKY_HAZE_FAR_SUN_INPUT)
        STRUCTURED_BUFFER(COMPOSITE_SKY_AP_LIGHTS_INPUT)
        STRUCTURED_BUFFER(COMPOSITE_SKY_AP_LIGHT_CLUSTERS_INPUT)
        SAMPLER(COMPOSITE_SKY_AP_SAMPLER)
        TEXTURE2D(COMPOSITE_SKY_TRANSMITTANCE_LUT_INPUT)
        TEXTURE2D(COMPOSITE_SKY_MULTISCATTERING_LUT_INPUT)
        TEXTURE2D(COMPOSITE_SKY_SKY_VIEW_LUT_INPUT)
        SAMPLER(COMPOSITE_SKY_SKY_VIEW_SAMPLER)
        TEXTURE2D(COMPOSITE_SKY_CLOUD_SKY_TRANSMITTANCE_LUT_INPUT)
        TEXTURE3D(COMPOSITE_SKY_CLOUD_SHADOW_MAP_INPUT)
        SAMPLER(COMPOSITE_SKY_CLOUD_NOISE_SAMPLER)
        TEXTURE2D(COMPOSITE_SKY_CLOUD_SECONDARY_LUT_INPUT)
        STRUCTURED_BUFFER(COMPOSITE_SKY_NIGHT_SKY_STAR_CELLS_INPUT)
        STRUCTURED_BUFFER(COMPOSITE_SKY_NIGHT_SKY_STARS_INPUT)
        STRUCTURED_BUFFER(COMPOSITE_SKY_NIGHT_SKY_MILKY_WAY_INPUT)
        TEXTURE2D(COMPOSITE_SKY_NIGHT_SKY_STARLIGHT_LOW_INPUT)
        TEXTURE2D(COMPOSITE_SKY_NIGHT_SKY_MOON_INPUT)

        RW_TEXTURE2D(COMPOSITE_PRIMARY_ALBEDO_INPUT_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_ACCUMULATED_FINAL_OUTPUT_INPUT_OUTPUT)

        RW_TEXTURE2D(COMPOSITE_FINAL_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_LAST_FINAL_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_ALPHA_BLEND_RADIANCE_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_DEBUG_VIEW_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_RAY_RECONSTRUCTION_HIT_DISTANCE_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_DLSS_NR_CONTROL_MASK_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_BIAS_CURRENT_COLOR_MASK_INPUT_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_PRIMARY_DEPTH_INPUT_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_PRIMARY_SCREEN_SPACE_MOTION_VECTOR_INPUT_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_PRIMARY_DEPTH_DLSSRR_INPUT_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_PRIMARY_SCREEN_SPACE_MOTION_VECTOR_DLSSRR_INPUT_OUTPUT)
        TEXTURE2D(COMPOSITE_PREVIOUS_SKY_COVER_INPUT)
        RW_TEXTURE2D(COMPOSITE_SKY_COVER_OUTPUT)
        RW_TEXTURE2D(COMPOSITE_PRIMARY_DISOCCLUSION_MASK_OUTPUT)
      END_PARAMETER()
    };

    PREWARM_SHADER_PIPELINE(CompositeShader);

    // The sky provider variants are used only while a sky provider renders, one for each haze, and the haze check
    // variant only while a haze check debug view is shown, see composite.comp.slang.
    Rc<DxvkShader> getCompositeShader(bool skyProviderActive, uint32_t debugView) {
      if (!skyProviderActive) {
        return CompositeShader::getShader();
      }
      if (!RtxNumos::hazeReplacesVolumetrics()) {
        return GET_SHADER_VARIANT(VK_SHADER_STAGE_COMPUTE_BIT, CompositeShader, composite_sky_provider);
      }
      return debugView >= DEBUG_VIEW_HAZE_GATE && debugView <= DEBUG_VIEW_HAZE_FULL_IDENTITY
        ? GET_SHADER_VARIANT(VK_SHADER_STAGE_COMPUTE_BIT, CompositeShader, composite_sky_provider_haze_check)
        : GET_SHADER_VARIANT(VK_SHADER_STAGE_COMPUTE_BIT, CompositeShader, composite_sky_provider_haze_v3);
    }

    struct CompositeShaderVariantPrewarmer {
      CompositeShaderVariantPrewarmer() {
        AutoShaderPipelinePrewarmer::registerComputeShaderForPrewarm([] {
          return getCompositeShader(true, DEBUG_VIEW_DISABLED);
        });
      }
    };

    CompositeShaderVariantPrewarmer s_compositeShaderVariantPrewarmer;
  }

  CompositePass::CompositePass(dxvk::DxvkDevice* device)
    : RtxPass(device)
    , m_vkd(device->vkd()),
    m_device(device) {
  }

  CompositePass::~CompositePass() {
  }

  void CompositePass::showStochasticAlphaBlendImguiSettings() {
    if (RemixGui::CollapsingHeader("Stochastic Alpha Blend")) {
      ImGui::Indent();
      RemixGui::Checkbox("Enable Stochastic Alpha Blend", &enableStochasticAlphaBlendObject());
      RemixGui::DragFloat("Max Blend Opacity", &stochasticAlphaBlendOpacityThresholdObject(), 0.005f, 0.0f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::Checkbox("Use Neighbor Search", &stochasticAlphaBlendUseNeighborSearchObject());
      RemixGui::Checkbox("Search The Same Object", &stochasticAlphaBlendSearchTheSameObjectObject());
      RemixGui::Checkbox("Share Search Result", &stochasticAlphaBlendShareNeighborsObject());
      RemixGui::Checkbox("Average Search Matches", &stochasticAlphaBlendAverageSearchMatchesObject());
      RemixGui::DragInt("Search Iterations", &stochasticAlphaBlendSearchIterationObject(), 0.1f, 1, 20, "%d", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Initial Search Radius", &stochasticAlphaBlendInitialSearchRadiusObject(), 0.01f, 1.0f, 20.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Radius Expand Factor", &stochasticAlphaBlendRadiusExpandFactorObject(), 0.01f, 1.0f, 5.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Neighbor Normal Similarity", &stochasticAlphaBlendNormalSimilarityObject(), 0.001f, 0.0f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Neighbor Depth Difference", &stochasticAlphaBlendDepthDifferenceObject(), 0.001f, 0.0f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Neighbor Planar Difference", &stochasticAlphaBlendPlanarDifferenceObject(), 0.001f, 0.0f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Backing Surface Distance", &stochasticAlphaBlendBackingDistanceObject(), 0.01f, 0.0f, 100.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::Checkbox("Use Radiance Volume", &stochasticAlphaBlendUseRadianceVolumeObject());
      RemixGui::DragFloat("Radiance Volume Multiplier", &stochasticAlphaBlendRadianceVolumeMultiplierObject(), 0.001f, 0.0f, 10.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::Checkbox("Discard Black Pixels", &stochasticAlphaBlendDiscardBlackPixelObject());
      RemixGui::Checkbox("Filter Stochastic Alpha Blend", &stochasticAlphaBlendEnableFilterObject());
      ImGui::Unindent();
    }
  }

  void CompositePass::showDepthBasedFogImguiSettings() {
    RemixGui::Checkbox("Enable Depth-Based Fog", &enableFogObject());

    ImGui::BeginDisabled(!enableFog());
    ImGui::Indent();
    RemixGui::Checkbox("Apply Fog to Sky", &fogApplyToSkyObject());
    RemixGui::DragFloat("Fog Color Scale", &fogColorScaleObject(), 0.01f, 0.0f, 10.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::DragFloat("Max Fog Distance", &maxFogDistanceObject(), 1.f, 0.0f, 0.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::Unindent();
    ImGui::EndDisabled();
  }

  void CompositePass::showImguiSettings() {
    ImGui::TextUnformatted("Signal Enablement");
    {
      ImGui::Indent();
      RemixGui::Checkbox("Primary Direct Diffuse", &compositePrimaryDirectDiffuseObject());
      RemixGui::Checkbox("Primary Direct Specular", &compositePrimaryDirectSpecularObject());
      RemixGui::Checkbox("Primary Indirect Diffuse", &compositePrimaryIndirectDiffuseObject());
      RemixGui::Checkbox("Primary Indirect Specular", &compositePrimaryIndirectSpecularObject());
      RemixGui::Checkbox("Secondary Combined Diffuse", &compositeSecondaryCombinedDiffuseObject());
      RemixGui::Checkbox("Secondary Combined Specular", &compositeSecondaryCombinedSpecularObject());
      ImGui::Unindent();
    }
  }

  void CompositePass::showAccumulationImguiSettings() {
    m_accumulation.showImguiSettings(
      RtxOptions::Accumulation::numberOfFramesToAccumulateObject(), 
      RtxOptions::Accumulation::blendModeObject(), 
      RtxOptions::Accumulation::resetOnCameraTransformChangeObject());
  }

  void CompositePass::showDenoiseImguiSettings() {
    const float prevBsdfPowers[2] = { dlssEnhancementDirectLightPower(), dlssEnhancementIndirectLightPower() };
    const float prevBsdfMaxValues[2] = { dlssEnhancementDirectLightMaxValue(), dlssEnhancementIndirectLightMaxValue() };
    float bsdfPowers[2] = { prevBsdfPowers[0], prevBsdfPowers[1] };
    float bsdfMaxValues[2] = { prevBsdfMaxValues[0], prevBsdfMaxValues[1] };

    RemixGui::Checkbox("Enhance BSDF Detail Under DLSS", &enableDLSSEnhancementObject());    
    RemixGui::Combo("Indirect Light Enhancement Mode", &dlssEnhancementModeObject(), "Laplacian\0Normal Difference\0");
    RemixGui::DragFloat2("Direct/Indirect Light Sharpness", bsdfPowers, 0.01f, 0.01f, 20.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::DragFloat2("Direct/Indirect Light Max Strength", bsdfMaxValues, 0.01f, 0.1f, 200.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::DragFloat("Pixel Highlight Reuse Strength", &pixelHighlightReuseStrengthObject(), 0.01f, 0.1f, 10.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::DragFloat("Indirect Light Min Sharpen Roughness", &dlssEnhancementIndirectLightMinRoughnessObject(), 0.01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::Checkbox("Use Post Filter", &usePostFilterObject());
    RemixGui::DragFloat("Post Filter Threshold", &postFilterThresholdObject(), 0.01f, 0.0f, 100.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);

    if (bsdfPowers[0] != prevBsdfPowers[0]) {
      RemixGui::CheckRtxOptionPopups(&dlssEnhancementDirectLightPowerObject());
    } else if (bsdfPowers[1] != prevBsdfPowers[1]) {
      RemixGui::CheckRtxOptionPopups(&dlssEnhancementIndirectLightPowerObject());
    }
    if (bsdfMaxValues[0] != prevBsdfMaxValues[0]) {
      RemixGui::CheckRtxOptionPopups(&dlssEnhancementDirectLightMaxValueObject());
    } else if (bsdfMaxValues[1] != prevBsdfMaxValues[1]) {
      RemixGui::CheckRtxOptionPopups(&dlssEnhancementIndirectLightMaxValueObject());
    }

    dlssEnhancementDirectLightPower.setDeferred(bsdfPowers[0]);
    dlssEnhancementIndirectLightPower.setDeferred(bsdfPowers[1]);
    dlssEnhancementDirectLightMaxValue.setDeferred(bsdfMaxValues[0]);
    dlssEnhancementIndirectLightMaxValue.setDeferred(bsdfMaxValues[1]);
  }

  void CompositePass::createConstantsBuffer()
  {
    DxvkBufferCreateInfo info;
    info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
    info.access = VK_ACCESS_TRANSFER_WRITE_BIT;
    info.size = sizeof(CompositeArgs);
    m_compositeConstants = m_device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Composite Args Constant Buffer");
  }

  Rc<DxvkBuffer> CompositePass::getCompositeConstantsBuffer() {
    if (m_compositeConstants == nullptr) {
      createConstantsBuffer();
    }
    assert(m_compositeConstants != nullptr);
    return m_compositeConstants;
  }
  
  bool CompositePass::isEnabled() const {
    // This pass is always enabled
    return true;
  }

  bool CompositePass::enableAccumulation() const {
    return RtxOptions::useDenoiserReferenceMode();
  }

  void CompositePass::onFrameBegin(
  Rc<DxvkContext>& ctx,
  const FrameBeginContext& frameBeginCtx) {

    RtxPass::onFrameBegin(ctx, frameBeginCtx);

    // Accumulation per-frame setup
    {
      const bool enableAccumulationChanged = m_enableAccumulation != enableAccumulation();

      // Ensure consistent state during frame due to RTX_OPTIONs changing asynchronously
      m_enableAccumulation = enableAccumulation();

      RtxContext& rtxCtx = dynamic_cast<RtxContext&>(*ctx.ptr());
      m_accumulation.onFrameBegin(
        rtxCtx, m_enableAccumulation, RtxOptions::Accumulation::numberOfFramesToAccumulate(),
        RtxOptions::Accumulation::resetOnCameraTransformChange());

      // Create/release accumulation buffer when needed
      if (enableAccumulationChanged) {
        if (m_enableAccumulation) {
          m_accumulatedFinalOutput = Resources::createImageResource(ctx, "accumulated final output", frameBeginCtx.downscaledExtent, VK_FORMAT_R32G32B32A32_SFLOAT);
        } else {
          m_accumulatedFinalOutput.reset();
        }
      }
    }

    const bool clearSkyHistory = DxvkRayReconstruction::clearSkyHistoryBehindParticles() && RtxOptions::isRayReconstructionEnabled();
    if (clearSkyHistory != m_clearSkyHistory) {
      m_clearSkyHistory = clearSkyHistory;
      createSkyCover(ctx, frameBeginCtx.downscaledExtent);
    }
  }

  void CompositePass::createDownscaledResource(Rc<DxvkContext>& ctx, const VkExtent3D& downscaledExtent) {
    m_accumulation.resetNumAccumulatedFrames();
    createSkyCover(ctx, downscaledExtent);
  }

  void CompositePass::createSkyCover(Rc<DxvkContext>& ctx, const VkExtent3D& downscaledExtent) {
    for (Resources::Resource& skyCover : m_skyCover) {
      skyCover.reset();
      if (m_clearSkyHistory) {
        skyCover = Resources::createImageResource(ctx, "sky cover", downscaledExtent, VK_FORMAT_R8_UNORM);
      }
    }
  }

  void CompositePass::dispatch(
    Rc<RtxContext> ctx,
    SceneManager& sceneManager,
    const Resources::RaytracingOutput& rtOutput,
    const Settings& settings)
  {
    const uint32_t frameIdx = ctx->getDevice()->getCurrentFrameId();

    CompositeArgs compositeArgs = {};
    compositeArgs.enableSeparatedDenoisers = rtOutput.m_raytraceArgs.enableSeparatedDenoisers;

    // Fill in accumulation args
    if (m_enableAccumulation) {
      m_accumulation.initAccumulationArgs(
        RtxOptions::Accumulation::blendMode(),
        compositeArgs.accumulationArgs);
    }

    // Inputs

    ctx->bindResourceView(COMPOSITE_SHARED_FLAGS_INPUT, rtOutput.m_sharedFlags.view, nullptr);
    ctx->bindResourceView(COMPOSITE_SHARED_RADIANCE_RG_INPUT, rtOutput.m_sharedRadianceRG.view, nullptr);
    ctx->bindResourceView(COMPOSITE_SHARED_RADIANCE_B_INPUT, rtOutput.m_sharedRadianceB.view, nullptr);
    ctx->bindResourceView(COMPOSITE_ATMOSPHERE_FOREGROUND_INPUT, rtOutput.m_atmosphereForeground.view, nullptr);
    ctx->bindResourceView(COMPOSITE_SECONDARY_HIT_DISTANCE_INPUT, rtOutput.m_secondaryHitDistance.view, nullptr);
    
    ctx->bindResourceView(COMPOSITE_PRIMARY_ATTENUATION_INPUT, rtOutput.m_primaryAttenuation.view, nullptr);
    
    // Note: Texture contains Base Reflectivity here (due to being before the demodulate pass)

    ctx->bindResourceView(COMPOSITE_PRIMARY_SPECULAR_ALBEDO_INPUT, rtOutput.m_primarySpecularAlbedo.view(Resources::AccessType::Read), nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_LINEAR_VIEW_Z_INPUT, rtOutput.m_primaryLinearViewZ.view, nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_VIRTUAL_WORLD_SHADING_NORMAL_INPUT, rtOutput.m_primaryVirtualWorldShadingNormalPerceptualRoughness.view, nullptr);

    ctx->bindResourceView(COMPOSITE_SECONDARY_ATTENUATION_INPUT, rtOutput.m_secondaryAttenuation.view, nullptr);
    ctx->bindResourceView(COMPOSITE_SECONDARY_ALBEDO_INPUT, rtOutput.m_secondaryAlbedo.view, nullptr);
    ctx->bindResourceView(COMPOSITE_SECONDARY_SPECULAR_ALBEDO_INPUT, rtOutput.m_secondarySpecularAlbedo.view(Resources::AccessType::Read), nullptr);

    // Note: These inputs may either be noisy or denoised depending on if the reference denoiser if enabled or if RayReconstruction is in use.
    ctx->bindResourceView(COMPOSITE_PRIMARY_DIRECT_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT, rtOutput.m_primaryDirectDiffuseRadiance.view(Resources::AccessType::Read), nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_DIRECT_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT, rtOutput.m_primaryDirectSpecularRadiance.view(Resources::AccessType::Read), nullptr);

    const bool isIndirectRadianceHitDistanceUsed = compositeArgs.enableSeparatedDenoisers;
    ctx->bindResourceView(COMPOSITE_PRIMARY_INDIRECT_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT, rtOutput.m_primaryIndirectDiffuseRadiance.view(Resources::AccessType::Read, isIndirectRadianceHitDistanceUsed), nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_INDIRECT_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT, rtOutput.m_primaryIndirectSpecularRadiance.view(Resources::AccessType::Read, isIndirectRadianceHitDistanceUsed), nullptr);

    ctx->bindResourceView(COMPOSITE_SECONDARY_COMBINED_DIFFUSE_RADIANCE_HIT_DISTANCE_INPUT, rtOutput.m_secondaryCombinedDiffuseRadiance.view(Resources::AccessType::Read), nullptr);
    ctx->bindResourceView(COMPOSITE_SECONDARY_COMBINED_SPECULAR_RADIANCE_HIT_DISTANCE_INPUT, rtOutput.m_secondaryCombinedSpecularRadiance.view(Resources::AccessType::Read), nullptr);

    const DxvkReSTIRGIRayQuery& restirGI = ctx->getCommonObjects()->metaReSTIRGIRayQuery();
    ctx->bindResourceView(COMPOSITE_BSDF_FACTOR_INPUT, rtOutput.m_bsdfFactor.view, nullptr);
    ctx->bindResourceView(COMPOSITE_BSDF_FACTOR2_INPUT, restirGI.getBsdfFactor2().view, nullptr);
    ctx->bindResourceView(COMPOSITE_PIXEL_SAMPLING_RATE_INPUT, rtOutput.m_sparseRenderingPixelSamplingRate.view, nullptr);
    ctx->bindResourceView(COMPOSITE_ALPHA_GBUFFER_INPUT, rtOutput.m_alphaBlendGBuffer.view, nullptr);
    ctx->bindResourceView(COMPOSITE_ACTIVE_PIXEL_MASK_INPUT, rtOutput.m_sparseRenderingActivePixelMask.view, nullptr);
    ctx->bindResourceView(COMPOSITE_ACTIVE_LOCAL_PIXEL_COORDS_INPUT, rtOutput.m_sparseRenderingActiveLocalPixelCoords.view, nullptr);

    // Note: Clamp to edge used to avoid interpolation to black on the edges of the view.
    Rc<DxvkSampler> linearSampler = ctx->getResourceManager().getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

    const RtxGlobalVolumetrics& globalVolumetrics = ctx->getCommonObjects()->metaGlobalVolumetrics();
    ctx->bindResourceView(COMPOSITE_VOLUME_FILTERED_RADIANCE_AGE_INPUT, globalVolumetrics.getCurrentVolumeAccumulatedRadianceAge().view, nullptr);
    ctx->bindResourceSampler(COMPOSITE_VOLUME_FILTERED_RADIANCE_AGE_INPUT, linearSampler);
    ctx->bindResourceView(COMPOSITE_VOLUME_FILTERED_RADIANCE_Y_INPUT, globalVolumetrics.getCurrentVolumeAccumulatedRadianceY().view, nullptr);
    ctx->bindResourceSampler(COMPOSITE_VOLUME_FILTERED_RADIANCE_Y_INPUT, linearSampler);
    ctx->bindResourceView(COMPOSITE_VOLUME_FILTERED_RADIANCE_CO_CG_INPUT, globalVolumetrics.getCurrentVolumeAccumulatedRadianceCoCg().view, nullptr);
    ctx->bindResourceSampler(COMPOSITE_VOLUME_FILTERED_RADIANCE_CO_CG_INPUT, linearSampler);

    // Inputs/Outputs

    ctx->bindResourceView(COMPOSITE_PRIMARY_ALBEDO_INPUT_OUTPUT, rtOutput.m_primaryAlbedo.view, nullptr);
    ctx->bindResourceView(COMPOSITE_ACCUMULATED_FINAL_OUTPUT_INPUT_OUTPUT, m_accumulatedFinalOutput.view, nullptr);

    // Outputs

    ctx->bindResourceView(COMPOSITE_FINAL_OUTPUT, rtOutput.m_compositeOutput.view(Resources::AccessType::Write), nullptr);
    ctx->bindResourceView(COMPOSITE_ALPHA_BLEND_RADIANCE_OUTPUT, rtOutput.m_alphaBlendRadiance.view(Resources::AccessType::Write), nullptr);
    ctx->bindResourceView(COMPOSITE_LAST_FINAL_OUTPUT, restirGI.isActive() ? restirGI.getLastCompositeOutput().view(Resources::AccessType::Write) : nullptr, nullptr);
    ctx->bindResourceView(COMPOSITE_BLUE_NOISE_TEXTURE, ctx->getResourceManager().getBlueNoiseTexture(ctx), nullptr);
    ctx->bindResourceView(COMPOSITE_VALUE_NOISE_SAMPLER, ctx->getResourceManager().getValueNoiseLut(ctx), nullptr);
    Rc<DxvkSampler> valueNoiseSampler = ctx->getResourceManager().getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_REPEAT);
    ctx->bindResourceSampler(COMPOSITE_VALUE_NOISE_SAMPLER, valueNoiseSampler);

    DebugView& debugView = ctx->getDevice()->getCommon()->metaDebugView();
    ctx->bindResourceView(COMPOSITE_DEBUG_VIEW_OUTPUT, debugView.getDebugOutput(), nullptr);
    ctx->bindResourceView(COMPOSITE_RAY_RECONSTRUCTION_HIT_DISTANCE_OUTPUT,
      ctx->useRayReconstruction() ? rtOutput.m_rayReconstructionHitDistance.view(Resources::AccessType::Write) : nullptr, nullptr);
    ctx->bindResourceView(COMPOSITE_DLSS_NR_CONTROL_MASK_OUTPUT, rtOutput.m_controlMask.view, nullptr);
    ctx->bindResourceView(COMPOSITE_BIAS_CURRENT_COLOR_MASK_INPUT_OUTPUT,
      rtOutput.m_sharedBiasCurrentColorMask.view(Resources::AccessType::ReadWrite), nullptr);
    // The cloud motion vector targets. Every path tracing pass that reads them has run by now, so the
    // composite can write the clouds' values for the upscalers and frame generation in place.
    ctx->bindResourceView(COMPOSITE_PRIMARY_DEPTH_INPUT_OUTPUT, rtOutput.m_primaryDepth.view, nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_SCREEN_SPACE_MOTION_VECTOR_INPUT_OUTPUT, rtOutput.m_primaryScreenSpaceMotionVector.view, nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_DEPTH_DLSSRR_INPUT_OUTPUT,
      ctx->useRayReconstruction() ? rtOutput.m_primaryDepthDLSSRR.view(Resources::AccessType::ReadWrite) : nullptr, nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_SCREEN_SPACE_MOTION_VECTOR_DLSSRR_INPUT_OUTPUT,
      ctx->useRayReconstruction() ? rtOutput.m_primaryScreenSpaceMotionVectorDLSSRR.view : nullptr, nullptr);
    const bool clearSkyHistory = m_clearSkyHistory && ctx->useRayReconstruction() && m_skyCover[0].isValid();
    ctx->bindResourceView(COMPOSITE_PREVIOUS_SKY_COVER_INPUT, clearSkyHistory ? m_skyCover[(frameIdx + 1) & 1].view : nullptr, nullptr);
    ctx->bindResourceView(COMPOSITE_SKY_COVER_OUTPUT, clearSkyHistory ? m_skyCover[frameIdx & 1].view : nullptr, nullptr);
    ctx->bindResourceView(COMPOSITE_PRIMARY_DISOCCLUSION_MASK_OUTPUT,
      clearSkyHistory ? rtOutput.m_primaryDisocclusionThresholdMix.view : nullptr, nullptr);
    const DomeLightArgs& domeLightArgs = sceneManager.getLightManager().getDomeLightArgs();
    ctx->bindResourceSampler(COMPOSITE_SKY_LIGHT_TEXTURE, linearSampler);
    if (domeLightArgs.active && domeLightArgs.textureIndex != BINDING_INDEX_INVALID) {
      RtxTextureManager& texManager = ctx->getCommonObjects()->getTextureManager();
      const TextureRef& domeLightTex = texManager.getTextureTable()[domeLightArgs.textureIndex];
      
      ctx->bindResourceView(COMPOSITE_SKY_LIGHT_TEXTURE, domeLightTex.getImageView(), nullptr);
    } else {
      ctx->bindResourceView(COMPOSITE_SKY_LIGHT_TEXTURE, ctx->getResourceManager().getSkyMatte(ctx).view, nullptr);
    }

    compositeArgs.camera = sceneManager.getCamera().getShaderConstants();
    compositeArgs.frameIdx = frameIdx;

    const std::optional<GameWaterFog> waterFog = gameWaterFog();
    if (enableFog() && waterFog.has_value()) {
      // The camera is under water, where the water's fog takes the place of every fog of the air.
      // Its color is one of the exposed picture, so it looks the same by day and at night.
      const float exposure = PreExposure::trackedExposure();
      const float level = std::isfinite(exposure) && exposure > 0.0f ? RtxOptions::skyBrightness() / exposure : 1.0f;
      const Vector3 color = waterFog->fog.color * (level * PreExposure::get());
      compositeArgs.fogMode = COMPOSITE_FOG_MODE_POWER;
      compositeArgs.fogColor = { color.x, color.y, color.z };
      compositeArgs.fogEnd = waterFog->fog.end;
      compositeArgs.fogScale = 1.0f / (waterFog->fog.end - waterFog->fog.start);
      compositeArgs.fogDensity = waterFog->fog.power;
      compositeArgs.maxFogDistance = maxFogDistance();
    // NUMOS's v3 haze owns the air in front of every pixel; the depth-based fog would count it twice.
    } else if (enableFog() && !RtxNumos::hazeReplacesVolumetrics()) {
      // Pre-exposure (rtx_pre_exposure.h): the fog colour is radiance.
      const float colorScale = fogColorScale() * PreExposure::get();
      auto& fog = settings.fog;
      compositeArgs.fogMode = static_cast<uint32_t>(fog.mode);
      compositeArgs.fogColor = { fog.color.x * colorScale, fog.color.y * colorScale, fog.color.z * colorScale };
      // Todo: Scene scale stuff ignored for now because scene scale stuff is not actually functioning properly. Add back in if it's ever fixed.
      // compositeArgs.fogEnd = fog.end * RtxOptions::sceneScale();
      // compositeArgs.fogScale = fog.scale * RtxOptions::sceneScale();
      // Note: Density can simply be divided by the scene scale factor to account for the fact that the distance in the exponent
      // will be in render units (scaled by the scene scale), not the original game's units it was targetted for.
      // compositeArgs.fogDensity = fabsf(fog.density) / RtxOptions::sceneScale();
      compositeArgs.fogEnd = fog.end;
      compositeArgs.fogScale = fog.scale;
      compositeArgs.fogDensity = fabsf(fog.density);
      compositeArgs.maxFogDistance = maxFogDistance();

      // The fog the game reports for its original sky takes the place of the fog of its draws. Its color has the scale
      // of the sky's picture, so far land fades into the horizon.
      if (const std::optional<GameSkyFog> skyFog = originalSkyFog()) {
        const Vector3 color = skyFog->color * (originalSkyBrightness() * PreExposure::get());
        compositeArgs.fogMode = COMPOSITE_FOG_MODE_POWER;
        compositeArgs.fogColor = { color.x, color.y, color.z };
        compositeArgs.fogEnd = skyFog->end;
        compositeArgs.fogScale = 1.0f / (skyFog->end - skyFog->start);
        compositeArgs.fogDensity = skyFog->power;
      }
    }

    // Combine the direct and indirect channels if the seperated denoiser is enabled, otherwise the channels will be combined
    // elsewhere before compositing.
    compositeArgs.debugKnob = ctx->getCommonObjects()->metaDebugView().debugKnob();
    compositeArgs.demodulateRoughness = settings.demodulateRoughness;
    compositeArgs.roughnessDemodulationOffset = settings.roughnessDemodulationOffset;
    compositeArgs.usePostFilter = usePostFilter()
      && (RtxOptions::useDenoiser() || RtxOptions::isRayReconstructionEnabled())
      && !RtxOptions::useDenoiserReferenceMode()
      && RtxOptions::useReSTIRGI();

    auto& rayReconstruction = ctx->getCommonObjects()->metaRayReconstruction();
    compositeArgs.postFilterThreshold = postFilterThreshold();
    compositeArgs.pixelHighlightReuseStrength = 1.0 / pixelHighlightReuseStrength();
    compositeArgs.enableRtxdi = RtxOptions::rtxdiActive();
    compositeArgs.enableReSTIRGI = RtxOptions::useReSTIRGI();
    compositeArgs.sparseRenderingArgs = rtOutput.m_raytraceArgs.sparseRenderingArgs;
    compositeArgs.volumeArgs = rtOutput.m_raytraceArgs.volumeArgs;
    // Sky provider (NUMOS): active only while it rendered this frame.
    ctx->getCommonObjects()->metaNumos().bindCompositeResources(*ctx, compositeArgs.skyProviderActive,
      compositeArgs.skyWorldUnitsPerKm, compositeArgs.skyRadianceScale, compositeArgs.skyHostSkyOverride,
      compositeArgs.skyCloudsValid);
    compositeArgs.skyIsBackdrop = rtOutput.m_raytraceArgs.backdropIntensity > 0.f;
    // Depth-based fog covers only a sky that nothing authored. The game's sky draws carry the game's own fog.
    const bool skyAuthored = settings.gameSkyRasterized || compositeArgs.skyProviderActive || compositeArgs.skyIsBackdrop || domeLightArgs.active;
    // The water around the camera lies before every sky.
    compositeArgs.fogApplyToSky = waterFog.has_value() || (fogApplyToSky() && !skyAuthored);
    // A submerged camera (any start-in medium): no aerial perspective, see composite_args.h.
    compositeArgs.skyCameraInMedium =
      waterFog.has_value() || rtOutput.m_raytraceArgs.startInMediumMaterialIndex != SURFACE_INDEX_INVALID ? 1u : 0u;
    // The upscaler's bias mask: NUMOS's layer share, and the unordered-emissive bits only where the
    // active upscaler's anti-ghost option asks for them (DLSS and ray reconstruction only).
    compositeArgs.skyWriteBiasMask = ctx->getCommonObjects()->metaNumos().writesUpscalerBiasMask() ? 1u : 0u;
    compositeArgs.skyBiasMaskKeepUnorderedEmissive =
      (RtxOptions::isDLSSEnabled() && ctx->getCommonObjects()->metaDLSS().biasCurrentColorEnabled()) ||
      (RtxOptions::isRayReconstructionEnabled() && rayReconstruction.biasCurrentColorEnabled()) ? 1u : 0u;
    compositeArgs.useRayReconstruction = ctx->useRayReconstruction();
    compositeArgs.cloudMotionVectors = ctx->getCommonObjects()->metaNumos().writesCloudMotionVectors();
    compositeArgs.cloudMotionVectorCoverage = RtxNumos::cloudMotionVectorCoverage();
    compositeArgs.cloudMotionVectorMissDepth = sceneManager.getGlobals().clearColorDepth;
    compositeArgs.enhanceAlbedo = ctx->useRayReconstruction() && rayReconstruction.enableDetailEnhancement();
    compositeArgs.writeRayReconstructionHitDistance = ctx->useRayReconstruction() ? 1u : 0u;
    compositeArgs.enableDlssNrVolumetricControlMask = rtOutput.m_raytraceArgs.enableDlssNrVolumetricControlMask;

    NrdArgs primaryDirectNrdArgs;
    NrdArgs primaryIndirectNrdArgs;
    NrdArgs secondaryNrdArgs;

    ctx->getDenoiseArgs(primaryDirectNrdArgs, primaryIndirectNrdArgs, secondaryNrdArgs);

    compositeArgs.primaryDirectMissLinearViewZ = primaryDirectNrdArgs.missLinearViewZ;

    const bool useDenoisedInputs = settings.isNRDPreCompositionDenoiserEnabled && !ctx->useRayReconstruction();

    compositeArgs.primaryDirectDenoiser = !useDenoisedInputs ? DENOISER_MODE_OFF :
      rtOutput.m_raytraceArgs.primaryDirectNrd.isReblurEnabled ? DENOISER_MODE_REBLUR : DENOISER_MODE_RELAX;
    compositeArgs.primaryIndirectDenoiser = !useDenoisedInputs ? DENOISER_MODE_OFF :
      rtOutput.m_raytraceArgs.primaryIndirectNrd.isReblurEnabled ? DENOISER_MODE_REBLUR : DENOISER_MODE_RELAX;
    compositeArgs.secondaryCombinedDenoiser = !useDenoisedInputs ? DENOISER_MODE_OFF :
      rtOutput.m_raytraceArgs.secondaryCombinedNrd.isReblurEnabled ? DENOISER_MODE_REBLUR : DENOISER_MODE_RELAX;

    compositeArgs.denoiserToFrame = 1.0f / primaryDirectNrdArgs.frameToDenoiser;

    compositeArgs.debugViewIdx = rtOutput.m_raytraceArgs.debugView;

    compositeArgs.compositePrimaryDirectDiffuse = compositePrimaryDirectDiffuse();
    compositeArgs.compositePrimaryDirectSpecular = compositePrimaryDirectSpecular();
    compositeArgs.compositePrimaryIndirectDiffuse = compositePrimaryIndirectDiffuse();
    compositeArgs.compositePrimaryIndirectSpecular = compositePrimaryIndirectSpecular();
    compositeArgs.compositeSecondaryCombinedDiffuse = compositeSecondaryCombinedDiffuse();
    compositeArgs.compositeSecondaryCombinedSpecular = compositeSecondaryCombinedSpecular();

    compositeArgs.enableStochasticAlphaBlend = enableStochasticAlphaBlend();
    compositeArgs.stochasticAlphaBlendEnableFilter = stochasticAlphaBlendEnableFilter();
    compositeArgs.stochasticAlphaBlendUseNeighborSearch = stochasticAlphaBlendUseNeighborSearch();
    compositeArgs.stochasticAlphaBlendSearchTheSameObject = stochasticAlphaBlendSearchTheSameObject();
    compositeArgs.stochasticAlphaBlendUseRadianceVolume = stochasticAlphaBlendUseRadianceVolume();
    compositeArgs.stochasticAlphaBlendSearchIteration = stochasticAlphaBlendSearchIteration();
    compositeArgs.stochasticAlphaBlendInitialSearchRadius = stochasticAlphaBlendInitialSearchRadius();
    compositeArgs.stochasticAlphaBlendRadiusExpandFactor = stochasticAlphaBlendRadiusExpandFactor();
    compositeArgs.stochasticAlphaBlendShareNeighbors = stochasticAlphaBlendShareNeighbors();
    compositeArgs.stochasticAlphaBlendAverageSearchMatches = stochasticAlphaBlendAverageSearchMatches();
    // The mask holds the logarithm of its values while Ray Reconstruction's prepass blurs it (geometry_resolver.slangh).
    compositeArgs.skyHistoryClearValue = !clearSkyHistory ? 0.0f
      : DxvkRayReconstruction::enableDisocclusionMaskBlur() ? 9.2103403719762f : 10000.0f;
    compositeArgs.stochasticAlphaBlendNormalSimilarity = stochasticAlphaBlendNormalSimilarity();
    compositeArgs.stochasticAlphaBlendDepthDifference = stochasticAlphaBlendDepthDifference();
    compositeArgs.stochasticAlphaBlendPlanarDifference = stochasticAlphaBlendPlanarDifference();
    compositeArgs.stochasticAlphaBlendBackingDistance = stochasticAlphaBlendBackingDistance();
    compositeArgs.stochasticAlphaBlendDiscardBlackPixel = stochasticAlphaBlendDiscardBlackPixel();
    compositeArgs.stochasticAlphaBlendRadianceVolumeMultiplier = stochasticAlphaBlendRadianceVolumeMultiplier();
    compositeArgs.alphaBlendSurfacePackMult = RtxOptions::getMeterToWorldUnitScale();
    
    // Pre-exposure (rtx_pre_exposure.h): radiance sources, like the sky and the dome light below.
    compositeArgs.clearColorFinalColor = sceneManager.getGlobals().clearColorFinalColor * PreExposure::get();

    // TODO: These are copied from raytrace_args.  Perhaps we should unify this...
    
    // We are going to use this value to perform some animations on GPU, to mitigate precision related issues loop time
    // at the 24 bit boundary (as we use a 8 bit scalar on top of this time which we want to fit into 32 bits without issues,
    // plus we also convert this value to a floating point value at some point as well which has 23 bits of precision).
    // Bitwise and used rather than modulus as well for slightly better performance.
    compositeArgs.timeSinceStartMS = static_cast<uint32_t>(GlobalTime::get().absoluteTimeMs()) & ((1U << 24U) - 1U);
    
    RayPortalManager::SceneData portalData = sceneManager.getRayPortalManager().getRayPortalInfoSceneData();
    compositeArgs.numActiveRayPortals = portalData.numActiveRayPortals;
    memcpy(&compositeArgs.rayPortalHitInfos[0], &portalData.rayPortalHitInfos, sizeof(portalData.rayPortalHitInfos));
    memcpy(&compositeArgs.rayPortalHitInfos[maxRayPortalCount], &portalData.previousRayPortalHitInfos, sizeof(portalData.previousRayPortalHitInfos));

    compositeArgs.domeLightArgs = domeLightArgs;
    compositeArgs.domeLightArgs.radiance = compositeArgs.domeLightArgs.radiance * PreExposure::get();
    compositeArgs.skyBrightness = originalSkyBrightness() * PreExposure::get();
    const bool sparseRenderingEnabled = rtOutput.m_raytraceArgs.sparseRenderingArgs.mode != SparseRenderingMode::Off;

    Rc<DxvkBuffer> cb = getCompositeConstantsBuffer();
    ctx->writeToBuffer(cb, 0, sizeof(CompositeArgs), &compositeArgs);
    ctx->getCommandList()->trackResource<DxvkAccess::Read>(cb);

    ctx->bindResourceBuffer(COMPOSITE_CONSTANTS_INPUT, DxvkBufferSlice(cb, 0, cb->info().size));
    VkExtent3D workgroups = util::computeBlockCount(rtOutput.m_compositeOutputExtent, VkExtent3D { COMPOSITE_THREAD_GROUP_WIDTH, COMPOSITE_THREAD_GROUP_HEIGHT, 1 });

    if (enableStochasticAlphaBlend()) {
      ScopedGpuProfileZone(ctx, "Composite Alpha Blend");
      ctx->setFramePassStage(RtxFramePassStage::CompositionAlphaBlend);
      ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, CompositeAlphaBlendShader::getShader());
      ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
      ctx->recordGpuStageTiming("CompositeAlphaBlend"); // Per-pass [PerfGpu] split
    }

    {
      ScopedGpuProfileZone(ctx, "Composition");
      ctx->setFramePassStage(RtxFramePassStage::Composition);
      ctx->bindShader(VK_SHADER_STAGE_COMPUTE_BIT, getCompositeShader(compositeArgs.skyProviderActive != 0, compositeArgs.debugViewIdx));
      ctx->dispatch(workgroups.width, workgroups.height, workgroups.depth);
    }

    // End frame from Composite Pass's perspective
    m_accumulation.onFrameEnd();
  }
} // namespace dxvk
