/*
* Copyright (c) 2024-2026, NVIDIA CORPORATION. All rights reserved.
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

#include "rtx_dlss.h"

namespace dxvk {
  class NGXRayReconstructionContext;
  class DxvkPipelineManager;
  class DxvkRayReconstruction : public DxvkDLSS {
  public:
    // Note: Values must match NVSDK_NGX_RayReconstruction_Hint_Render_Preset in nvsdk_ngx_defs_dlssd.h.
    // A, B and C are the CNN models. The SDK header no longer defines them, and only nvngx_dlssd.dll
    // versions before 310.4 accept them. G and later are unused.
    enum class RayReconstructionPreset : uint32_t {
      Default = 0,
      A = 1,
      B = 2,
      C = 3,
      D = 4,
      E = 5,
      F = 6,
    };

    static bool isCnnPreset(RayReconstructionPreset preset) {
      return preset == RayReconstructionPreset::A || preset == RayReconstructionPreset::B || preset == RayReconstructionPreset::C;
    }

    explicit DxvkRayReconstruction(DxvkDevice* device);

    bool supportsRayReconstruction() const;

    void prewarmShaders(DxvkPipelineManager& pipelineManager) const;

    void showRayReconstructionImguiSettings(bool showAdvancedSettings);

    void dispatch(
      Rc<RtxContext> ctx,
      DxvkBarrierSet& barriers,
      const Resources::RaytracingOutput& rtOutput,
      bool resetHistory = false,
      float frameTimeMilliseconds = 16.0f);

    void release();

    bool useRayReconstruction() const;

    void setSettings(const uint32_t displaySize[2], const DLSSProfile profile, uint32_t outRenderSize[2]);

    virtual void onDestroy();

    RTX_OPTION("rtx.rayreconstruction", PathTracerPreset, pathTracerPreset, PathTracerPreset::RayReconstruction, 
               "Path tracer preset to use when Ray Reconstruction is enabled.");
    RTX_OPTION("rtx.rayreconstruction", bool, useSpecularHitDistance, true, "Use specular hit distance to reduce ghosting.\n");
    RTX_OPTION("rtx.rayreconstruction", bool, preserveSettingsInNativeMode, false, "Preserve settings when switched to native mode, otherwise the default preset will be applied.\n");
    RTX_OPTION("rtx.rayreconstruction", bool, combineSpecularAlbedo, true, "Combine primary and secondary specular albedo to improve DLSS-RR reflection quality.\n");
    RTX_OPTION("rtx.rayreconstruction", bool, enableDetailEnhancement, true, "Enable detail enhancement filter to enhance normal map details.\n");
    RTX_OPTION("rtx.rayreconstruction", bool, smoothPreExposureSteps, true,
               "Keeps DLSS Ray Reconstruction's input at a steady brightness scale when the pre-exposure steps, and only moves it, slowly, when it is more than 6 stops away. "
               "Without it, each step looks like all light changing at once, and the image darkens and blurs for about a second. The final brightness is the same.\n");
    RTX_OPTION("rtx.rayreconstruction", bool, demodulateRoughness, true, "Demodulate roughness to enhance roughness details.\n");
    RTX_OPTION("rtx.rayreconstruction", float, upscalerRoughnessDemodulationOffset, 1.5f, "Strength of upscaler roughness demodulation. Only used by DLSS-RR.");
    RTX_OPTION("rtx.rayreconstruction", float, upscalerRoughnessDemodulationMultiplier, 0.15f, "Multiplier of upscaler roughness demodulation to suppress noise. Only used by DLSS-RR.");
    RTX_OPTION("rtx.rayreconstruction", bool, enableDisocclusionMaskBlur, false, "Enables blurring of disocclusion mask to suppress instabilities due to abrupt mask value changes.");
    RTX_OPTION("rtx.rayreconstruction", uint, disocclusionMaskBlurRadius, 32, "Pixel radius to use for blurring disocclusion mask.");
    RTX_OPTION("rtx.rayreconstruction", float, disocclusionMaskBlurNormalizedGaussianWeightSigma, 0.5f,
               "Normalized Gaussian weight sigma to use for blurring disocclusion mask.\n"
               "The sigma is applied to the normalized blur kernel radius extents (i.e. <0, 1>).");
      RTX_OPTION("rtx.rayreconstruction", bool, invalidateHistoryForAnimatedWater, false,
                 "Adds animated water surfaces to the disocclusion mask, making DLSS Ray Reconstruction discard their temporal history every frame.\n"
                 "This suppresses ghosting from the water's per-frame normal variation, but can introduce shimmering on objects seen through or near the water, so it is disabled by default.\n"
                 "Enable it for content whose animated water ghosts noticeably.");
    RTX_OPTION("rtx.rayreconstruction", bool, clearSkyHistoryBehindParticles, false,
               "Makes DLSS Ray Reconstruction discard the temporal history of a sky pixel for a few frames after smoke, dust or another see-through layer has moved off it.\n"
               "Enable it when faint smoke or dust leaves a smudge in a smooth sky that stays for seconds. Sky that nothing has passed before keeps its history, so stars stay steady.");
    RTX_OPTION_ARGS("rtx.rayreconstruction", RayReconstructionPreset, preset, RayReconstructionPreset::Default,
                    "Render preset for Ray Reconstruction. Default = 0 (DLSS picks the best preset), A = 1, B = 2, C = 3, D = 4, E = 5, F = 6.\n"
                    "A, B and C are the CNN models, which cost less than the transformer models on older and mobile GPUs.\n"
                    "They need an nvngx_dlssd.dll older than version 310.4 in the runtime folder (.trex).\n"
                    "With a newer DLL they fall back to Default and log a warning.",
                    args.environment = "RTX_RAY_RECONSTRUCTION_PRESET",
                    args.flags = RtxOptionFlags::UserSetting);

    // Anti-Ghost (the dev menu's toggle): the geometry resolver's unordered-emissive bias mask.
    bool biasCurrentColorEnabled() const { return m_biasCurrentColorEnabled; }

  private:
    void initializeRayReconstruction(Rc<DxvkContext> pRenderContext);
    // This frame's multiplier on the pre-exposed input (1 until a pre-exposure step, then held, see dispatch).
    float updateInputScale(bool resetHistory);

    bool                        m_biasCurrentColorEnabled = true;
    RayReconstructionPreset     m_prevPreset;
    bool                        m_cnnPresetWarningLogged = false;
    float                       m_inputScaleStops = 0.0f;  // log2 of the input's scale over P

    Rc<DxvkBuffer> m_constants;
    std::unique_ptr<NGXRayReconstructionContext> m_rayReconstructionContext;
  };
} // namespace dxvk
