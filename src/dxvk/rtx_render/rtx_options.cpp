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
#include "rtx_options.h"

#include <filesystem>
#include <mutex>
#include <nvapi.h>
#include "../imgui/imgui.h"
#include "rtx_terrain_baker.h"
#include "rtx_nee_cache.h"
#include "rtx_rtxdi_rayquery.h"
#include "rtx_restir_gi_rayquery.h"
#include "rtx_composite.h"
#include "rtx_demodulate.h"
#include "rtx_dlfg.h"
#include "rtx_fork_fsr.h"
#include "rtx_neural_radiance_cache.h"
#include "rtx_ray_reconstruction.h"
#include "../util/util_global_time.h"

#include "dxvk_device.h"
#include "rtx_global_volumetrics.h"
#include "rtx_scene_manager.h"
#include "rtx_sharc.h"
#include "rtx_pt_performance.h"
#include "rtx_fork_sccr_shell.h"
#include "rtx_sparse_rendering.h"
#include "rtx_numos_settings.h"
#include "rtx_raster_particles.h"
#include "rtx_vram_budget.h"
#include "rtx_xess.h"

namespace dxvk {
  // Declared in rtx_fork_hooks.h, which is too heavy to include here. Implemented in rtx_fork_fsr.cpp.
  namespace fork_hooks {
    bool fsrUpscalerAvailable();
  }

  namespace {
    // Sets the sky's GPU cost level (rtx.atmosphere.qualityLevel): 0 is High, 1 Medium, 2 Low.
    void setNumosQualityLevel(int32_t level) {
      const NumosSettings::Entry* entry = NumosSettings::find("rtx.atmosphere.qualityLevel");
      if (entry != nullptr && entry->intOption != nullptr) {
        entry->intOption->setDeferred(level);
        Logger::info(str::format("[RTX] Graphics preset sky quality level: ", level, "."));
      }
    }
  }

  RtxOptions* RtxOptions::s_instance = nullptr;
  HashRule RtxOptions::s_geometryHashGenerationRule = 0;
  HashRule RtxOptions::s_geometryAssetHashRule = 0;

  void RtxOptions::graphicsPresetOnChange(DxvkDevice* device) {
    // device will be nullptr during initial config loading.
    if (device == nullptr) {
      return;
    }

    // When switching to Custom preset, migrate ALL Quality layer settings to User layer.
    // This allows users to customize settings that were previously controlled by the preset.
    // NOTE: this does not run during the initial load due to the device nullptr check above.
    if (RtxOptions::graphicsPreset() == GraphicsPreset::Custom) {
      const RtxOptionLayer* qualityLayer = RtxOptionLayer::getQualityLayer();
      const RtxOptionLayer* userLayer = RtxOptionLayer::getUserLayer();
      
      if (qualityLayer && userLayer) {
        // Runtime fallbacks are not the user's choice, so they are dropped rather than saved with the user settings.
        dropFallbacksFromQualityLayer();
        // Migrate ALL options from Quality layer to User layer (not just those with the flag)
        for (auto& [hash, optionPtr] : RtxOptionImpl::getGlobalOptionMap()) {
          optionPtr->moveLayerValue(qualityLayer, userLayer);
        }
        Logger::info("[Graphics Preset] Switched to Custom - Quality settings migrated to User layer");
      }
      return;  // Don't apply preset settings when Custom - Quality layer is now empty
    }

    // TODO[REMIX-1482]: Currently tests expect to skip applying the graphics preset, so this needs to be skipped in test runs.
    // When we fix tests to actually use the preset, the if statement should be removed.
    if (env::getEnvVar("DXVK_TERMINATE_APP_FRAME") == "" ||
        env::getEnvVar("DXVK_GRAPHICS_PRESET_TYPE") != "0") {
      RtxOptions::updateGraphicsPresets(device);
    }
  }

  void RtxOptions::showUICursorOnChange(DxvkDevice* device) {
    if (ImGui::GetCurrentContext() != nullptr) {
      auto& io = ImGui::GetIO();
      io.MouseDrawCursor = RtxOptions::showUICursor() && RtxOptions::showUI() != UIType::None;
    }
  }

  void RtxOptions::onAdvanceTimeChanged(DxvkDevice* device) {
    GlobalTime::get().setAdvanceTime(RtxOptions::advanceTime());
  }

  void RtxOptions::ViewModel::enableOnChange(DxvkDevice* device) {
    if (device) {
      // The GPU can still be rendering earlier frames with the scene, so the clear runs right after this callback,
      // where it has a context to flush and waits for the GPU (SceneManager::clearIfRequested).
      device->getCommon()->getSceneManager().requestClear();
    }
  }

  namespace {
    bool migrateHashSet(const GenericValue& src, GenericValue& dst, bool destHasExistingValue) {
      HashSetLayer* sourceHashSet = src.hashSet;
      HashSetLayer* destHashSet = dst.hashSet;
      if (!sourceHashSet || sourceHashSet->empty() || !destHashSet) {
        return false;
      }
      // Union merge for hash sets
      destHashSet->mergeFrom(*sourceHashSet);
      return true;
    }
  }
  void RtxOptions::dynamicDecalTexturesOnChange(DxvkDevice* device) {
    if (dynamicDecalTextures.migrateValuesTo(&decalTextures, migrateHashSet)) {
      dynamicDecalTextures.clearFromStrongerLayers(RtxOptionLayer::getDefaultLayer());
      Logger::info("[Deprecated Config] rtx.dynamicDecalTextures has been deprecated, "
                   "we have moved all your textures from this list to rtx.decalTextures, "
                   "no further action is required from you. "
                   "Please re-save your rtx config to get rid of this message.");
    }
  }

  void RtxOptions::singleOffsetDecalTexturesOnChange(DxvkDevice* device) {
    if (singleOffsetDecalTextures.migrateValuesTo(&decalTextures, migrateHashSet)) {
      singleOffsetDecalTextures.clearFromStrongerLayers(RtxOptionLayer::getDefaultLayer());
      Logger::info("[Deprecated Config] rtx.singleOffsetDecalTextures has been deprecated, "
                   "we have moved all your textures from this list to rtx.decalTextures, "
                   "no further action is required from you. "
                   "Please re-save your rtx config to get rid of this message.");
    }
  }

  void RtxOptions::nonOffsetDecalTexturesOnChange(DxvkDevice* device) {
    if (nonOffsetDecalTextures.migrateValuesTo(&decalTextures, migrateHashSet)) {
      nonOffsetDecalTextures.clearFromStrongerLayers(RtxOptionLayer::getDefaultLayer());
      Logger::info("[Deprecated Config] rtx.nonOffsetDecalTextures has been deprecated, "
                   "we have moved all your textures from this list to rtx.decalTextures, "
                   "no further action is required from you. "
                   "Please re-save your rtx config to get rid of this message.");
    }
  }

  void RtxOptions::updateUpscalerFromDlssPreset() {
    // Code-driven changes for DLSS preset (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);

    if (RtxOptions::Automation::disableUpdateUpscaleFromDlssPreset()) {
      return;
    }

    switch (dlssPreset()) {
      // TODO[REMIX-4105] all of these are used right after being set, so this needs to be setImmediately.
      // This should be addressed by REMIX-4109 if that is done before REMIX-4105 is fully cleaned up.
      case DlssPreset::Off:
        upscalerType.setImmediately(UpscalerType::None);
        reflexMode.setImmediately(ReflexMode::None);
        break;
      case DlssPreset::On:
        upscalerType.setImmediately(UpscalerType::DLSS);
        qualityDLSS.setImmediately(DLSSProfile::Auto);
        reflexMode.setImmediately(ReflexMode::LowLatency); // Reflex uses ON under G (not Boost)
        break;
      case DlssPreset::Custom:
        break;
    }
  }

  void RtxOptions::updateUpscalerFromNisPreset() {
    // Code-driven changes for NIS preset (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);

    switch (nisPreset()) {
    case NisPreset::Performance:
      resolutionScale.setDeferred(0.5f);
      break;
    case NisPreset::Balanced:
      resolutionScale.setDeferred(0.66f);
      break;
    case NisPreset::Quality:
      resolutionScale.setDeferred(0.75f);
      break;
    case NisPreset::Fullscreen:
      resolutionScale.setDeferred(1.0f);
      break;
    }
  }

  void RtxOptions::updateUpscalerFromTaauPreset() {
    // Code-driven changes for TAAU preset (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);

    switch (taauPreset()) {
    case TaauPreset::UltraPerformance:
      resolutionScale.setDeferred(0.33f);
      break;
    case TaauPreset::Performance:
      resolutionScale.setDeferred(0.5f);
      break;
    case TaauPreset::Balanced:
      resolutionScale.setDeferred(0.66f);
      break;
    case TaauPreset::Quality:
      resolutionScale.setDeferred(0.75f);
      break;
    case TaauPreset::Fullscreen:
      resolutionScale.setDeferred(1.0f);
      break;
    }
  }

  void RtxOptions::updatePresetFromUpscaler() {
    // Code-driven changes for upscaler preset (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);

    if (RtxOptions::upscalerType() == UpscalerType::None &&
        reflexMode() == ReflexMode::None) {
      RtxOptions::dlssPreset.setDeferred(DlssPreset::Off);
    } else if (RtxOptions::upscalerType() == UpscalerType::DLSS &&
               reflexMode() == ReflexMode::LowLatency) {
      if ((graphicsPreset() == GraphicsPreset::Ultra || graphicsPreset() == GraphicsPreset::High) &&
          qualityDLSS() == DLSSProfile::Auto) {
        RtxOptions::dlssPreset.setDeferred(DlssPreset::On);
      } else {
        RtxOptions::dlssPreset.setDeferred(DlssPreset::Custom);
      }
    } else {
      RtxOptions::dlssPreset.setDeferred(DlssPreset::Custom);
    }

    switch (RtxOptions::upscalerType()) {
      case UpscalerType::NIS: {
        const float nisResolutionScale = resolutionScale();
        if (nisResolutionScale <= 0.5f) {
          RtxOptions::nisPreset.setDeferred(NisPreset::Performance);
        } else if (nisResolutionScale <= 0.66f) {
          RtxOptions::nisPreset.setDeferred(NisPreset::Balanced);
        } else if (nisResolutionScale <= 0.75f) {
          RtxOptions::nisPreset.setDeferred(NisPreset::Quality);
        } else {
          RtxOptions::nisPreset.setDeferred(NisPreset::Fullscreen);
        }
        break;
      }
      case UpscalerType::TAAU: {
        const float taauResolutionScale = resolutionScale();
        if (taauResolutionScale <= 0.33f) {
          RtxOptions::taauPreset.setDeferred(TaauPreset::UltraPerformance);
        } else if (taauResolutionScale <= 0.5f) {
          RtxOptions::taauPreset.setDeferred(TaauPreset::Performance);
        } else if (taauResolutionScale <= 0.66f) {
          RtxOptions::taauPreset.setDeferred(TaauPreset::Balanced);
        } else if (taauResolutionScale <= 0.75f) {
          RtxOptions::taauPreset.setDeferred(TaauPreset::Quality);
        } else {
          RtxOptions::taauPreset.setDeferred(TaauPreset::Fullscreen);
        }
        break;
      }
      default:
        break;
    }
  }

  static bool queryNvidiaArchInfo(NV_GPU_ARCH_INFO& archInfo) {
    NvAPI_Status status;
    status = NvAPI_Initialize();
    if (status != NVAPI_OK) {
      return false;
    }
    
    NvPhysicalGpuHandle nvGPUHandle[NVAPI_MAX_PHYSICAL_GPUS];
    NvU32 GpuCount;
    status = NvAPI_EnumPhysicalGPUs(nvGPUHandle, &GpuCount);
    if (status != NVAPI_OK) {
      return false;
    }
    
    assert(GpuCount > 0);

    archInfo.version = NV_GPU_ARCH_INFO_VER;
    // Note: Currently only using the first returned GPU Handle. Ideally this should use the GPU Handle Vulkan is using
    // though in the case of a mixed architecture multi-GPU system.
    status = NvAPI_GPU_GetArchInfo(nvGPUHandle[0], &archInfo);
    return status == NVAPI_OK;
  }

  NV_GPU_ARCHITECTURE_ID RtxOptions::getNvidiaArch() {
    NV_GPU_ARCH_INFO archInfo;
    if (queryNvidiaArchInfo(archInfo) == false) {
      return NV_GPU_ARCHITECTURE_TU100;
    }
    
    return archInfo.architecture_id;
  }

  NV_GPU_ARCH_IMPLEMENTATION_ID RtxOptions::getNvidiaChipId() {
    NV_GPU_ARCH_INFO archInfo;
    if (queryNvidiaArchInfo(archInfo) == false) {
      return NV_GPU_ARCH_IMPLEMENTATION_TU100;
    }
    
    return archInfo.implementation_id;
  }

  IntegrateIndirectMode RtxOptions::resolvedIntegrateIndirectMode() {
    return (RtxSharc::indirectFromCache() || PtPerformance::indirectFromCache()) ? IntegrateIndirectMode::Sharc : integrateIndirectMode();
  }

  bool RtxOptions::resolvedDenoiseDirectAndIndirectLightingSeparately() {
    const bool performanceCombines = PtPerformance::active() && PtPerformance::combinedDenoiser() && !isRayReconstructionEnabled();
    return denoiseDirectAndIndirectLightingSeparately() && !performanceCombines;
  }

  uint8_t RtxOptions::resolvedPathMinBounces() {
    // A first bounce ended by Russian roulette would leave the shaded pixel without indirect light this frame,
    // and the SHARC update would lose the path.
    return PtPerformance::active() ? uint8_t(1) : pathMinBounces();
  }

  uint8_t RtxOptions::resolvedPathMaxBounces() {
    if (!PtPerformance::active()) {
      return pathMaxBounces();
    }

    // A SHARC hit ends the path whatever the limit, so the extra bounce is only taken by rays that miss the cache.
    const bool extraBounce = PtPerformance::cacheMissExtraBounce() && resolvedIntegrateIndirectMode() == IntegrateIndirectMode::Sharc;
    return uint8_t(PtPerformance::resolvedIndirectBounces() + (extraBounce ? 1 : 0));
  }

  void RtxOptions::updatePathTracerPreset(PathTracerPreset preset) {
    // Code-driven changes for path tracer preset (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);

    if (preset == PathTracerPreset::RayReconstruction) {
      // RTXDI
      DxvkRtxdiRayQuery::stealBoundaryPixelSamplesWhenOutsideOfScreen.setDeferred(false);
      DxvkRtxdiRayQuery::permutationSamplingNthFrame.setDeferred(1);
      DxvkRtxdiRayQuery::enableDenoiserConfidence.setDeferred(false);
      DxvkRtxdiRayQuery::initialSampleCount.setDeferred(3);
      DxvkRtxdiRayQuery::spatialSamples.setDeferred(2);
      DxvkRtxdiRayQuery::disocclusionSamples.setDeferred(2);
      DxvkRtxdiRayQuery::enableSampleStealing.setDeferred(false);

      // ReSTIR GI
      if (integrateIndirectMode() == IntegrateIndirectMode::ReSTIRGI) {
        DxvkReSTIRGIRayQuery::setToRayReconstructionPreset();
      }

      // Integrator
      minOpaqueDiffuseLobeSamplingProbability.setDeferred(0.05f);
      minOpaqueSpecularLobeSamplingProbability.setDeferred(0.05f);
      enableFirstBounceLobeProbabilityDithering.setDeferred(false);
      russianRouletteMode.setDeferred(RussianRouletteMode::SpecularBased);

      // NEE Cache
      NeeCachePass::enableModeAfterFirstBounce.setDeferred(NeeEnableMode::All);

      // Demodulate
      DemodulatePass::enableDirectLightBoilingFilter.setDeferred(false);

      // Composite
      CompositePass::postFilterThreshold.setDeferred(10.0f);
      CompositePass::usePostFilter.setDeferred(false);

    } else if (preset == PathTracerPreset::Default) {
      // This is the default setting used by NRD
      // RTXDI
      DxvkRtxdiRayQuery::stealBoundaryPixelSamplesWhenOutsideOfScreenObject().resetToDefault();
      DxvkRtxdiRayQuery::permutationSamplingNthFrameObject().resetToDefault();
      DxvkRtxdiRayQuery::enableDenoiserConfidenceObject().resetToDefault();
      DxvkRtxdiRayQuery::enableBestLightSamplingObject().resetToDefault();
      DxvkRtxdiRayQuery::initialSampleCountObject().resetToDefault();
      DxvkRtxdiRayQuery::spatialSamplesObject().resetToDefault();
      DxvkRtxdiRayQuery::disocclusionSamplesObject().resetToDefault();
      DxvkRtxdiRayQuery::enableSampleStealingObject().resetToDefault();

      // ReSTIR GI
      if (integrateIndirectMode() == IntegrateIndirectMode::ReSTIRGI) {
        DxvkReSTIRGIRayQuery::setToNRDPreset();
      }

      // Integrator
      minOpaqueDiffuseLobeSamplingProbabilityObject().resetToDefault();
      minOpaqueSpecularLobeSamplingProbabilityObject().resetToDefault();
      enableFirstBounceLobeProbabilityDitheringObject().resetToDefault();
      russianRouletteModeObject().resetToDefault();

      // NEE Cache
      NeeCachePass::enableModeAfterFirstBounceObject().resetToDefault();

      // Demodulate
      DemodulatePass::enableDirectLightBoilingFilterObject().resetToDefault();

      // Composite
      CompositePass::postFilterThresholdObject().resetToDefault();
      CompositePass::usePostFilterObject().resetToDefault();
    }
  }

  void RtxOptions::updateLightingSetting() {
    // Code-driven changes for lighting setting (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);

    if (RtxOptions::isRayReconstructionEnabled()) {
      updatePathTracerPreset(DxvkRayReconstruction::pathTracerPreset());
      return;
    }

    // NRD always gets the sampling it is tuned for, whichever upscaler runs.
    // The native mode preserve option only applies while NRD is not denoising.
    const bool isNative = RtxOptions::upscalerType() == UpscalerType::None;
    const bool isNrdDenoising = RtxOptions::useDenoiser() && !RtxOptions::useDenoiserReferenceMode();
    if (isNrdDenoising || !isNative || !DxvkRayReconstruction::preserveSettingsInNativeMode()) {
      updatePathTracerPreset(PathTracerPreset::Default);
    }
  }

  void RtxOptions::updateGraphicsPresets(DxvkDevice* device) {
    // Code-driven changes for graphics preset (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);

    // Handle Automatic Graphics Preset (From configuration/default)

    if (RtxOptions::graphicsPreset() == GraphicsPreset::Auto) {
      const DxvkDeviceInfo& deviceInfo = device->adapter()->devicePropertiesExt();
      const uint32_t vendorID = deviceInfo.core.properties.vendorID;
      
      // Default updateGraphicsPresets value, don't want to hit this path intentionally or Low settings will be used
      assert(vendorID != 0);

      Logger::info("Automatic Graphics Preset in use (Set rtx.graphicsPreset to something other than Auto use a non-automatic preset)");

      GraphicsPreset preferredDefault = GraphicsPreset::Low;

      if (vendorID == static_cast<uint32_t>(DxvkGpuVendor::Nvidia)) {
        const NV_GPU_ARCHITECTURE_ID archId = getNvidiaArch();

        if (archId < NV_GPU_ARCHITECTURE_TU100) {
          // Pre-Turing
          Logger::info("NVIDIA architecture without HW RTX support detected, setting default graphics settings to Low, but your experience may not be optimal");
          preferredDefault = GraphicsPreset::Low;
        } else if (archId < NV_GPU_ARCHITECTURE_GA100) {
          // Turing
          Logger::info("NVIDIA Turing architecture detected, setting default graphics settings to Low");
          preferredDefault = GraphicsPreset::Low;
        } else if (archId < NV_GPU_ARCHITECTURE_AD100) {
          // Ampere
          Logger::info("NVIDIA Ampere architecture detected, setting default graphics settings to Medium");
          preferredDefault = GraphicsPreset::Medium;
        } else if (archId < NV_GPU_ARCHITECTURE_GB200) {
          // Ada
          Logger::info("NVIDIA Ada architecture detected, setting default graphics settings to Medium");
          preferredDefault = GraphicsPreset::High;
        } else {
          // Blackwell and beyond
          Logger::info("NVIDIA Blackwell architecture detected, setting default graphics settings to Medium");
          preferredDefault = GraphicsPreset::High;
        }
      } else {
        // Default to low if we don't know the hardware
        Logger::info("Non-NVIDIA architecture detected, setting default graphics settings to Low");
        preferredDefault = GraphicsPreset::Low;

        // Setup some other known good defaults for other IHVs.
        RtxOptions::resolutionScale.setDeferred(0.5f);
        // Todo: Currently this code is needed to allow the the non-DLSS upscaling paths to reflect the
        // resolution scale setting otherwise the resolution scale may be automatically updated to match
        // some other preset whenever something like updateUpscalerFromTaauPreset is called. Ideally the
        // resolution scale and these presets would not be so disconnected like this (or maybe
        // updatePresetFromUpscaler just needs to be called in the right places).
        RtxOptions::nisPreset.setDeferred(NisPreset::Performance);
        RtxOptions::taauPreset.setDeferred(TaauPreset::Performance);
        // Without DLSS, replaceUnsupportedUpscaler selects FSR or XeSS, so their presets match the resolution scale.
        DxvkFSR::FSROptions::preset.setDeferred(FSRPreset::Performance);
        DxvkXeSS::XessOptions::preset.setDeferred(XeSSPreset::Performance);
      }

      // figure out how much vidmem we have
      VkPhysicalDeviceMemoryProperties memProps = device->adapter()->memoryProperties();
      VkDeviceSize vidMemSize = 0;
      for (uint32_t i = 0; i < memProps.memoryTypeCount; i++) {
        if (memProps.memoryTypes[i].propertyFlags == VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
          vidMemSize = memProps.memoryHeaps[memProps.memoryTypes[i].heapIndex].size;
          break;
        }
      }

      // for 8GB GPUs we lower the quality even further.
      if (vidMemSize <= 8ull * 1024 * 1024 * 1024) {
        Logger::info("8GB GPU detected, lowering quality setting.");
        preferredDefault = (GraphicsPreset)std::clamp((int)preferredDefault + 1, (int) GraphicsPreset::Medium, (int) GraphicsPreset::Low);
        RtxOptions::lowMemoryGpu.setDeferred(true);
      } else {
        RtxOptions::lowMemoryGpu.setDeferred(false);
      }

      // Auto selects Medium at most. The High tier above only keeps 8 GB Ada and newer GPUs on Medium.
      if (static_cast<int>(preferredDefault) < static_cast<int>(GraphicsPreset::Medium)) {
        preferredDefault = GraphicsPreset::Medium;
      }

      // graphicsPreset itself should go to User layer, not Quality layer
      // (graphicsPreset controls what goes into Quality, it's not controlled BY Quality)
      {
        RtxOptionLayerTarget userTarget(RtxOptionEditTarget::User);
        RtxOptions::graphicsPreset.setImmediately(preferredDefault);
      }
    }

    auto common = device->getCommon();
    DxvkPostFx& postFx = common->metaPostFx();
    DxvkRtxdiRayQuery& rtxdiRayQuery = common->metaRtxdiRayQuery();
    DxvkReSTIRGIRayQuery& restirGiRayQuery = common->metaReSTIRGIRayQuery();

    // Handle Graphics Presets
    bool isRayReconstruction = RtxOptions::isRayReconstructionEnabled();

    auto lowGraphicsPresetCommonSettings = [&]() {
      pathMinBounces.setDeferred(0);
      pathMaxBounces.setDeferred(2);
      enableTransmissionApproximationInIndirectRays.setDeferred(true);
      enableUnorderedEmissiveParticlesInIndirectRays.setDeferred(false);
      denoiseDirectAndIndirectLightingSeparately.setDeferred(false);
      enableUnorderedResolveInIndirectRays.setDeferred(false);
      NeeCachePass::enable.setDeferred(isRayReconstruction);
      rtxdiRayQuery.enableRayTracedBiasCorrection.setDeferred(false);
      restirGiRayQuery.biasCorrectionMode.setDeferred(ReSTIRGIBiasCorrection::BRDF);
      restirGiRayQuery.useReflectionReprojection.setDeferred(false);
      // Note: Blended surfaces such as window glass resolve as opaque hits without stochastic alpha blending.
      common->metaComposite().enableStochasticAlphaBlend.setDeferred(true);
      postFx.enable.setDeferred(false);
    };

    const uint32_t deviceVendorID = device->adapter()->devicePropertiesExt().core.properties.vendorID;
    const bool isNvidiaGpu = deviceVendorID == static_cast<uint32_t>(DxvkGpuVendor::Nvidia);

    // Every preset selects SHARC on GPUs that support it, and ReSTIR GI on the others.
    // Off NVIDIA, SHARC runs as compute kernels with inline ray queries (DxvkPathtracerIntegrateIndirect::sharcUsesCompute).
    // NRC runs only on NVIDIA GPUs, so it is chosen by hand with the Custom preset. Its tier still follows the preset.
    auto setIndirectPreset = [&](RtxSharc::QualityPreset sharcPreset, NeuralRadianceCache::QualityPreset nrcPreset) {
      NeuralRadianceCache& nrc = common->metaNeuralRadianceCache();
      if (nrc.checkIsSupported(device)) {
        nrc.setQualityPreset(nrcPreset);
      }
      // TODO[REMIX-4105] a frame that uses NRC where it isn't supported crashes, and a lower layer may select NRC,
      // so this needs to be setImmediately.
      const char* sharcMissingFeature = RtxSharc::missingFeature(device);
      if (sharcMissingFeature == nullptr) {
        RtxOptions::integrateIndirectMode.setImmediately(IntegrateIndirectMode::Sharc);
        common->metaSharc().setQualityPreset(sharcPreset);
        Logger::info(str::format("[RTX] Graphics preset indirect lighting: SHARC (",
                                 isNvidiaGpu ? "NVIDIA GPU" : "compute kernels", ", vendor ID 0x", std::hex, deviceVendorID, ")."));
      } else {
        RtxOptions::integrateIndirectMode.setImmediately(IntegrateIndirectMode::ReSTIRGI);
        Logger::info(str::format("[RTX] Graphics preset indirect lighting: ReSTIR GI (SHARC needs ", sharcMissingFeature,
                                 ", vendor ID 0x", std::hex, deviceVendorID, ")."));
      }
    };

    // Sets the sparse rendering rate at the reference render resolution and how it scales with the render resolution.
    auto applySparseRenderingPreset = [](const float samplingRate,
                                         const float samplingRateResolutionExponent,
                                         const bool enableSparseAwareAlphaBlendSearch) {
      SparseRendering::Options::enableAdaptiveSamplingRate.setDeferred(true);
      SparseRendering::Options::samplingRate.setDeferred(samplingRate);
      SparseRendering::Options::samplingRateResolutionExponent.setDeferred(samplingRateResolutionExponent);
      SparseRendering::Options::enableSparseAwareAlphaBlendSearch.setDeferred(enableSparseAwareAlphaBlendSearch);
    };

    assert(graphicsPreset() != GraphicsPreset::Auto);

    RtxGlobalVolumetrics& volumetrics = device->getCommon()->metaGlobalVolumetrics();

    // The previous preset's frame generation preset is cleared, so only Medium, Low and Very Low select the
    // lightweight model.
    {
      std::lock_guard<RtxOptionMutex> lock(RtxOptionImpl::getUpdateMutex());
      DxvkDLFG::litePreset.disableLayerValue(RtxOptionLayer::getQualityLayer());
    }

    // Performance mode runs on Medium, Low and Very Low, and is off on Ultra and High. Its rtx.ptPerformance.* tuning keeps its defaults.
    if (graphicsPreset() != GraphicsPreset::Custom) {
      PtPerformance::enable.setDeferred(graphicsPreset() == GraphicsPreset::Medium || graphicsPreset() == GraphicsPreset::Low ||
                                 graphicsPreset() == GraphicsPreset::VeryLow);
    }

    // How long idle replacement-texture mips and micromaps stay in memory. Lower presets target cards with less of it.
    if (graphicsPreset() == GraphicsPreset::Ultra) {
      VramBudget::idleMipFrames.setDeferred(7200);
      VramBudget::idleMicromapFrames.setDeferred(3600);
    } else if (graphicsPreset() == GraphicsPreset::High) {
      VramBudget::idleMipFrames.setDeferred(3600);
      VramBudget::idleMicromapFrames.setDeferred(1800);
    } else if (graphicsPreset() == GraphicsPreset::Medium || graphicsPreset() == GraphicsPreset::Low ||
               graphicsPreset() == GraphicsPreset::VeryLow) {
      VramBudget::idleMipFrames.setDeferred(1800);
      VramBudget::idleMicromapFrames.setDeferred(900);
    }

    if (graphicsPreset() == GraphicsPreset::Ultra) {
      pathMinBounces.setDeferred(1);
      pathMaxBounces.setDeferred(4);
      enableTransmissionApproximationInIndirectRays.setDeferred(false);
      enableUnorderedEmissiveParticlesInIndirectRays.setDeferred(true);
      denoiseDirectAndIndirectLightingSeparately.setDeferred(true);
      enableUnorderedResolveInIndirectRays.setDeferred(true);
      NeeCachePass::enable.setDeferred(true);

      russianRouletteMaxContinueProbability.setDeferred(0.9f);
      russianRoulette1stBounceMinContinueProbability.setDeferred(0.6f);

      rtxdiRayQuery.enableRayTracedBiasCorrection.setDeferred(true);
      restirGiRayQuery.biasCorrectionMode.setDeferred(ReSTIRGIBiasCorrection::PairwiseRaytrace);
      restirGiRayQuery.useReflectionReprojection.setDeferred(true);
      common->metaComposite().enableStochasticAlphaBlend.setDeferred(true);
      postFx.enable.setDeferred(true);

      volumetrics.setQualityLevel(RtxGlobalVolumetrics::Ultra);
      volumetrics.setConsumerCacheQualityLevel(RtxGlobalVolumetrics::Ultra);
      setIndirectPreset(RtxSharc::QualityPreset::Ultra, NeuralRadianceCache::QualityPreset::Ultra);
      SccrShellManager::setQualityLevel(SccrShellManager::Quality::High);
      RtxRasterParticles::setQualityLevel(3);
      setNumosQualityLevel(0);
      SparseRendering::Options::enableSparseRendering.setDeferred(false);

    } else if (graphicsPreset() == GraphicsPreset::High) {
      // High uses upstream RTX Remix's Ultra path settings with a lighter SHaRC update than Ultra.
      pathMinBounces.setDeferred(1);
      pathMaxBounces.setDeferred(4);
      enableTransmissionApproximationInIndirectRays.setDeferred(false);
      enableUnorderedEmissiveParticlesInIndirectRays.setDeferred(true);
      denoiseDirectAndIndirectLightingSeparately.setDeferred(true);
      enableUnorderedResolveInIndirectRays.setDeferred(true);
      NeeCachePass::enable.setDeferred(true);

      rtxdiRayQuery.enableRayTracedBiasCorrection.setDeferred(true);
      restirGiRayQuery.biasCorrectionMode.setDeferred(ReSTIRGIBiasCorrection::PairwiseRaytrace);
      restirGiRayQuery.useReflectionReprojection.setDeferred(true);
      common->metaComposite().enableStochasticAlphaBlend.setDeferred(true);
      postFx.enable.setDeferred(true);

      russianRouletteMaxContinueProbability.setDeferred(0.9f);
      russianRoulette1stBounceMinContinueProbability.setDeferred(0.6f);

      volumetrics.setQualityLevel(RtxGlobalVolumetrics::Ultra);
      volumetrics.setConsumerCacheQualityLevel(RtxGlobalVolumetrics::Ultra);
      setIndirectPreset(RtxSharc::QualityPreset::High, NeuralRadianceCache::QualityPreset::Ultra);
      SccrShellManager::setQualityLevel(SccrShellManager::Quality::High);
      RtxRasterParticles::setQualityLevel(2);
      setNumosQualityLevel(1);
      // Sparse rendering needs Ray Reconstruction to fill in the pixels it skips.
      SparseRendering::Options::enableSparseRendering.setDeferred(isRayReconstruction);
      applySparseRenderingPreset(0.357f, 0.69f, true);

    } else if (graphicsPreset() == GraphicsPreset::Medium) {
      DxvkDLFG::litePreset.setDeferred(true);

      lowGraphicsPresetCommonSettings();

      russianRouletteMaxContinueProbability.setDeferred(0.7f);
      russianRoulette1stBounceMinContinueProbability.setDeferred(0.4f);

      volumetrics.setQualityLevel(RtxGlobalVolumetrics::Medium);
      volumetrics.setConsumerCacheQualityLevel(RtxGlobalVolumetrics::Medium);
      setIndirectPreset(RtxSharc::QualityPreset::Medium, NeuralRadianceCache::QualityPreset::Medium);
      SccrShellManager::setQualityLevel(SccrShellManager::Quality::Medium);
      RtxRasterParticles::setQualityLevel(1);
      setNumosQualityLevel(2);
      // Sparse rendering needs Ray Reconstruction to fill in the pixels it skips.
      SparseRendering::Options::enableSparseRendering.setDeferred(isRayReconstruction);
      applySparseRenderingPreset(0.228f, 0.83f, true);
    } else if (graphicsPreset() == GraphicsPreset::Low || graphicsPreset() == GraphicsPreset::VeryLow) {
      DxvkDLFG::litePreset.setDeferred(true);

      lowGraphicsPresetCommonSettings();

      // One indirect bounce. SHARC still adds the further bounces from its cache at that vertex.
      pathMaxBounces.setDeferred(1);

      russianRouletteMaxContinueProbability.setDeferred(0.7f);
      russianRoulette1stBounceMinContinueProbability.setDeferred(0.4f);

      volumetrics.setQualityLevel(RtxGlobalVolumetrics::Low);
      volumetrics.setConsumerCacheQualityLevel(RtxGlobalVolumetrics::Low);
      setIndirectPreset(RtxSharc::QualityPreset::Medium, NeuralRadianceCache::QualityPreset::Medium);
      SccrShellManager::setQualityLevel(SccrShellManager::Quality::Low);
      RtxRasterParticles::setQualityLevel(0);
      setNumosQualityLevel(2);
      SparseRendering::Options::enableSparseRendering.setDeferred(isRayReconstruction);
      applySparseRenderingPreset(0.125f, 0.83f, false);
    }

    // Ensure we are using auto DLSS profile since we will be relying on quality downgrades for Medium/Low settings
    //  and if the user has specified a custom DLSS override, we should respect that.
    if (dlssPreset() != DlssPreset::Custom) {
      qualityDLSS.setDeferred(DLSSProfile::Auto);
    }

    // else Graphics Preset == Custom
    updateLightingSetting();
  }

  void RtxOptions::updateRaytraceModePresets(const uint32_t vendorID, const VkDriverId driverID) {
    // Handle Automatic Raytrace Mode Preset (From configuration/default)

    if (RtxOptions::raytraceModePreset() == RaytraceModePreset::Auto) {
      Logger::info("Automatic Raytrace Mode Preset in use (Set rtx.raytraceModePreset to something other than Auto use a non-automatic preset)");

      // Note: Left undefined as these values are initialized in all paths.
      DxvkPathtracerGbuffer::RaytraceMode preferredGBufferRaytraceMode;
      DxvkPathtracerIntegrateDirect::RaytraceMode preferredIntegrateDirectRaytraceMode;
      DxvkPathtracerIntegrateIndirect::RaytraceMode preferredIntegrateIndirectRaytraceMode;

      preferredGBufferRaytraceMode = DxvkPathtracerGbuffer::RaytraceMode::RayQuery;
      preferredIntegrateDirectRaytraceMode = DxvkPathtracerIntegrateDirect::RaytraceMode::RayQuery;

      // Indirect lighting uses Trace Ray only on NVIDIA; every other GPU uses Ray Query for all passes.
      if (vendorID == static_cast<uint32_t>(DxvkGpuVendor::Nvidia)) {
        Logger::info("NVIDIA architecture detected, setting default raytrace modes to Trace Ray (Indirect Integrate) and Ray Query (GBuffer, Direct Integrate)");

        preferredIntegrateIndirectRaytraceMode = DxvkPathtracerIntegrateIndirect::RaytraceMode::TraceRay;
      } else {
        Logger::info(str::format("Non-NVIDIA GPU detected (driver ID ", uint32_t(driverID), "), setting default raytrace modes to Ray Query"));

        preferredIntegrateIndirectRaytraceMode = DxvkPathtracerIntegrateIndirect::RaytraceMode::RayQuery;
      }

      RtxOptions::renderPassGBufferRaytraceMode.setDeferred(preferredGBufferRaytraceMode);
      RtxOptions::renderPassIntegrateDirectRaytraceMode.setDeferred(preferredIntegrateDirectRaytraceMode);
      RtxOptions::renderPassIntegrateIndirectRaytraceMode.setDeferred(preferredIntegrateIndirectRaytraceMode);
    }
  }

  void RtxOptions::resetUpscaler() {
    // Code-driven changes for upscaler reset (automatically routes to User layer when preset is Custom)
    RtxOptionLayerTarget layerTarget(RtxOptionEditTarget::Derived);
    
    RtxOptions::upscalerType.setDeferred(UpscalerType::DLSS);
    reflexMode.setDeferred(ReflexMode::LowLatency);
  }

  void RtxOptions::replaceUnsupportedUpscaler(DxvkDevice* device) {
    DxvkObjects* common = device->getCommon();
    DxvkFSR& fsr = common->metaFSR();

    UpscalerFallback::Selected selected = UpscalerFallback::Selected::Other;
    if (upscalerType() == UpscalerType::DLSS) {
      selected = UpscalerFallback::Selected::DLSS;
    } else if (upscalerType() == UpscalerType::FSR) {
      selected = UpscalerFallback::Selected::FSR;
    } else if (upscalerType() == UpscalerType::XeSS) {
      selected = UpscalerFallback::Selected::XeSS;
    } else if (upscalerType() == UpscalerType::TAAU) {
      selected = UpscalerFallback::Selected::TAAU;
    }

    // Only the selected upscaler's support is queried, so a supported DLSS never loads the FSR DLLs.
    UpscalerFallback::Device support {};
    support.dlssSupported = selected == UpscalerFallback::Selected::DLSS && common->metaDLSS().supportsDLSS();
    if (selected == UpscalerFallback::Selected::FSR || (selected == UpscalerFallback::Selected::DLSS && !support.dlssSupported)) {
      support.fsrCanUpscale = fork_hooks::fsrUpscalerAvailable() && fsr.canUpscale();
      support.xessSupported = !support.fsrCanUpscale && common->metaXeSS().supportsXeSS();
    }

    // DLSS-SR only runs while the Ray Reconstruction option is off, so without this nothing would upscale the image.
    if (support.dlssSupported && enableRayReconstruction() && !common->metaRayReconstruction().supportsRayReconstruction()) {
      ONCE(Logger::warn("[RTX] DLSS Ray Reconstruction is not supported on this device or its DLL is missing, so DLSS runs without it."));
      setFallback(enableRayReconstruction, false);
      // The upscaler and the lighting settings below read the option in this frame.
      enableRayReconstruction.setImmediately(false, fallbackLayer());
      updateLightingSetting();
    }

    const bool fsrWasFallback = fsr.upscalerFallback().fsrChosenAsFallback();
    const bool wasReplacingFailedDlss = fsr.upscalerFallback().replacingFailedDlss();
    const UpscalerFallback::Action action = fsr.upscalerFallback().update(selected, support);
    const UpscalerFallback::Failure* failure = fsr.upscalerFallback().replacedFailure();

    // The replacement may denoise with NRD instead of Ray Reconstruction, which needs other sampling settings.
    if (wasReplacingFailedDlss && failure != nullptr) {
      updateLightingSetting();
    }

    UpscalerType replacement = UpscalerType::TAAU;
    const char* replacementName = "TAA-U";
    switch (action) {
    case UpscalerFallback::Action::Keep:
      return;
    case UpscalerFallback::Action::KeepUserFsrThatCannotStart:
      ONCE(Logger::warn("[RTX] FSR was selected but could not start on this device, so the image is not upscaled. Select another upscaler."));
      return;
    case UpscalerFallback::Action::UseFSR:
      replacement = UpscalerType::FSR;
      replacementName = "FSR";
      break;
    case UpscalerFallback::Action::UseXeSS:
      replacement = UpscalerType::XeSS;
      replacementName = "XeSS";
      break;
    case UpscalerFallback::Action::UseTAAU:
      break;
    }

    if (fsrWasFallback) {
      Logger::info(str::format("[RTX] FSR, picked because ", failure != nullptr ? failure->featureName : "DLSS",
        failure != nullptr ? " failed" : " is not supported", ", could not start on this device, so the upscaler is ", replacementName, "."));
    } else {
      ONCE(Logger::info(str::format("[RTX] DLSS is not supported on this device, so the upscaler is ", replacementName, ".")));
    }
    // A fallback is not the user's choice, so it stays out of the saved user settings.
    setFallback(upscalerType, replacement);
  }

  namespace {
    // Returns the free part of the driver's budget for the largest device-local heap, in MiB.
    uint64_t freeVideoMemoryMib(const DxvkDevice* device) {
      const DxvkAdapterMemoryInfo memoryInfo = device->adapter()->getMemoryHeapInfo();
      VkDeviceSize largestBudget = 0;
      VkDeviceSize free = 0;
      for (uint32_t i = 0; i < memoryInfo.heapCount; i++) {
        const DxvkAdapterMemoryHeapInfo& heap = memoryInfo.heaps[i];
        if ((heap.heapFlags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && heap.memoryBudget > largestBudget) {
          largestBudget = heap.memoryBudget;
          free = heap.memoryBudget - std::min(heap.memoryAllocated, heap.memoryBudget);
        }
      }
      return free >> 20;
    }
  }

  void RtxOptions::replaceFailedUpscaler(DxvkDevice* device, UpscalerType failed, const char* failedName, bool hadStarted, bool outOfVideoMemory) {
    // An upscaler at a high output resolution needs several hundred MiB.
    constexpr uint64_t kLowVideoMemoryMib = 512;

    assert(failed == UpscalerType::DLSS || failed == UpscalerType::XeSS);

    DxvkObjects* common = device->getCommon();
    DxvkFSR& fsr = common->metaFSR();

    // The same order as for an unsupported DLSS. Going through the fallback state also lets
    // replaceUnsupportedUpscaler replace a fallback FSR that cannot start.
    UpscalerFallback::Device support {};
    if (failed == UpscalerType::DLSS) {
      support.fsrCanUpscale = fork_hooks::fsrUpscalerAvailable() && fsr.canUpscale();
      support.xessSupported = !support.fsrCanUpscale && common->metaXeSS().supportsXeSS();
    }

    const uint64_t freeMib = freeVideoMemoryMib(device);
    const UpscalerFallback::Failure failure {
      failed == UpscalerType::XeSS ? UpscalerFallback::Selected::XeSS : UpscalerFallback::Selected::DLSS,
      failedName, hadStarted, outOfVideoMemory || freeMib < kLowVideoMemoryMib };
    const bool alreadyLogged = fsr.upscalerFallback().replacingFailure();
    const UpscalerFallback::Action action = fsr.upscalerFallback().updateFailed(failure, support);

    UpscalerType replacement = UpscalerType::TAAU;
    const char* replacementName = "TAA-U";
    if (action == UpscalerFallback::Action::UseFSR) {
      replacement = UpscalerType::FSR;
      replacementName = "FSR";
    } else if (action == UpscalerFallback::Action::UseXeSS) {
      replacement = UpscalerType::XeSS;
      replacementName = "XeSS";
    }

    if (!alreadyLogged) {
      const std::string cause = describeUpscalerFailureCause(failure);
      Logger::err(str::format("[RTX] ", describeUpscalerFailure(failure, replacementName), cause.empty() ? "" : " ", cause,
        " Free video memory now: ", freeMib, " MiB."));
    }
    setFallback(upscalerType, replacement);
  }

  const RtxOptionLayer* RtxOptions::fallbackLayer() {
    return RtxOptionLayer::getQualityLayer();
  }

  namespace {
    struct RecordedFallback {
      RtxOptionImpl* option;
      int value;
    };
    std::mutex s_fallbackMutex;
    std::vector<RecordedFallback> s_fallbacks;
  }

  void RtxOptions::recordFallback(RtxOptionImpl& option, int value) {
    std::lock_guard<std::mutex> lock(s_fallbackMutex);
    for (RecordedFallback& fallback : s_fallbacks) {
      if (fallback.option == &option) {
        fallback.value = value;
        return;
      }
    }
    s_fallbacks.push_back({ &option, value });
  }

  void RtxOptions::dropFallbacksFromQualityLayer() {
    const RtxOptionLayer* qualityLayer = RtxOptionLayer::getQualityLayer();
    std::lock_guard<std::mutex> lock(s_fallbackMutex);
    for (const RecordedFallback& fallback : s_fallbacks) {
      // A value the preset or a later write put there since is not the fallback any more, so it is kept.
      const GenericValue* value = fallback.option->getGenericValue(qualityLayer);
      if (value == nullptr) {
        continue;
      }
      const OptionType type = fallback.option->getType();
      const bool isFallback =
        (type == OptionType::Bool && value->b == (fallback.value != 0)) ||
        (type == OptionType::Int && value->i == fallback.value);
      if (isFallback) {
        fallback.option->disableLayerValue(qualityLayer);
        Logger::info(str::format("[RTX] Graphics preset switched to Custom: the fallback value of ",
                                 fallback.option->getFullName(), " is not kept in the user settings."));
      }
    }
    s_fallbacks.clear();
  }

  std::string RtxOptions::getCurrentDirectory() {
    return std::filesystem::current_path().string();
  }

  bool RtxOptions::needsMeshBoundingBox() {
    return AntiCulling::isObjectAntiCullingEnabled() ||
           AntiCulling::isLightAntiCullingEnabled() ||
           TerrainBaker::needsTerrainBaking() ||
           enableAlwaysCalculateAABB() ||
           NeeCachePass::enable();
  }

  void RtxOptions::resolveTransparencyThresholdOnChange(DxvkDevice* device) {
    // Adjust valid range on resolveOpaquenessThreshold to prevent value below resolveTransparencyThreshold
    resolveOpaquenessThresholdObject().setMinValue(resolveTransparencyThreshold());
  }

  void RtxOptions::pathMinBouncesOnChange(DxvkDevice* device) {
    // Adjust valid range on pathMaxBounces to prevent value below pathMinBounces
    pathMaxBouncesObject().setMinValue(pathMinBounces());
  }

  void RtxOptions::pathMaxBouncesOnChange(DxvkDevice* device) {
    // Adjust valid range on pathMinBounces to prevent value above pathMaxBounces
    pathMinBouncesObject().setMaxValue(pathMaxBounces());
  }

  void RtxOptions::rayPortalModelTextureHashesOnChange(DxvkDevice* device) {
    // Ensure the Ray Portal texture hashes are always in pairs of 2 and don't exceed maxRayPortalCount
    std::vector<XXH64_hash_t> trimmedHashes = rayPortalModelTextureHashes();
    
    // Must be a multiple of 2
    if (trimmedHashes.size() % 2 == 1) {
      trimmedHashes.pop_back();
    }
    
    // Must not exceed maxRayPortalCount
    if (trimmedHashes.size() > maxRayPortalCount) {
      trimmedHashes.erase(trimmedHashes.begin() + maxRayPortalCount, trimmedHashes.end());
    }
    
    // Only update if the value changed
    if (trimmedHashes != rayPortalModelTextureHashes()) {
      rayPortalModelTextureHashesObject().setDeferred(trimmedHashes);
    }
  }

  void RtxOptions::geometryGenerationHashRuleStringOnChange(DxvkDevice* device) {
    s_geometryHashGenerationRule = createRule("Geometry generation", geometryGenerationHashRuleString());
  }

  void RtxOptions::geometryAssetHashRuleStringOnChange(DxvkDevice* device) {
    s_geometryAssetHashRule = createRule("Geometry asset", geometryAssetHashRuleString());
  }

  void RtxOptions::rayPortalSamplingWeightMinDistanceOnChange(DxvkDevice* device) {
    // Adjust valid range on rayPortalSamplingWeightMaxDistance to prevent value below min distance
    rayPortalSamplingWeightMaxDistanceObject().setMinValue(rayPortalSamplingWeightMinDistance());
  }

  void RtxOptions::rayPortalSamplingWeightMaxDistanceOnChange(DxvkDevice* device) {
    // Adjust valid range on rayPortalSamplingWeightMinDistance to prevent value above max distance
    rayPortalSamplingWeightMinDistanceObject().setMaxValue(rayPortalSamplingWeightMaxDistance());
  }

  void ViewDistanceOptions::distanceFadeMinOnChange(DxvkDevice* device) {
    // Adjust valid range on distanceFadeMax to prevent value below distanceFadeMin
    distanceFadeMaxObject().setMinValue(distanceFadeMin());
  }

  void ViewDistanceOptions::distanceFadeMaxOnChange(DxvkDevice* device) {
    // Adjust valid range on distanceFadeMin to prevent value above distanceFadeMax
    distanceFadeMinObject().setMaxValue(distanceFadeMax());
  }
}
