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
#pragma once

#include "rtx_resources.h"
#include "rtx_options.h"

struct RaytraceArgs;

namespace dxvk {
  class Config;
  class RtxContext;

  class DxvkRtxdiRayQuery {

  public:

    DxvkRtxdiRayQuery(DxvkDevice* device);
    ~DxvkRtxdiRayQuery() = default;

    void dispatch(RtxContext* ctx, const Resources::RaytracingOutput& rtOutput);
    void dispatchGradient(RtxContext* ctx, const Resources::RaytracingOutput& rtOutput);
    void dispatchConfidence(RtxContext* ctx, const Resources::RaytracingOutput& rtOutput);

    void showImguiSettings();
    void setRaytraceArgs(Resources::RaytracingOutput& rtOutput) const;
    bool getEnableDenoiserConfidence(RtxContext& ctx) const;
    // Returns true if denoiser gradient calculation is enabled and actually consumed downstream
    // (the confidence signal of an NRD primary denoiser or ReSTIR GI lighting validation).
    bool getEnableDenoiserGradient(RtxContext& ctx) const;
    // Whether the options ask for the confidence signal of the NRD denoiser, one of the two readers of the gradients.
    // The other is the lighting validation of ReSTIR GI.
    static bool isDenoiserConfidenceRequested() { return enableTemporalReuse() && enableDenoiserConfidence(); }

    // The sampling settings in effect. Performance mode's reduced direct light (rtx.ptPerformance.reducedDirectLight) lowers the
    // options' values while it applies.
    static uint32_t effectiveInitialSampleCount();
    static bool effectiveRayTracedBiasCorrection();
    static uint32_t effectiveSpatialSamples();
    static uint32_t effectiveDisocclusionSamples();
    
    RTX_OPTION("rtx.di", bool, enableCrossPortalLight, true, "");
    RTX_OPTION("rtx.di", bool, enableInitialVisibility, true, "Whether to trace a visibility ray for the light sample selected in the initial sampling pass.");
    RTX_OPTION("rtx.di", bool, distantLightVisibility, false,
               "Traces a shadow ray for the distant light (sun or moon) candidate in RTXDI initial sampling before it "
               "competes with the local lights, and drops the candidate when it is blocked. Turn it on where a sun or moon "
               "is present but blocked, as in interiors that keep the outdoor sun: without it the blocked sun wins against "
               "the lamps in many pixels, and lamp light becomes sparse, speckled and too dark. Costs up to one extra "
               "shadow ray per pixel in RTXDI mode, where both a distant and a local light can light the pixel. Applies "
               "in performance mode too. Light BVH sampling ignores it.");
    RTX_OPTION_ARGS("rtx.di", bool, enableBestLightSampling, true, "Whether to include a single best light from the previous frame's pixel neighborhood into initial sampling.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.di", bool, enableRayTracedBiasCorrection, true, "Whether to use ray traced bias correction in the spatial reuse pass.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.di", bool, enableSampleStealing, true, "No visibile IQ gains, but exhibits considerable perf drop (8% in integrate pass).",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.di", bool, stealBoundaryPixelSamplesWhenOutsideOfScreen, true, "Steal screen boundary samples when a hit point is outside the screen.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx.di", bool, enableSpatialReuse, true, "Whether to apply spatial reuse.");
    RTX_OPTION("rtx.di", bool, enableTemporalBiasCorrection, true, "");
    RTX_OPTION("rtx.di", bool, enableTemporalReuse, true, "Whether to apply temporal reuse.");
    RTX_OPTION("rtx.di", bool, enableDiscardInvisibleSamples, true, "Whether to discard reservoirs that are determined to be invisible in final shading.");
    RTX_OPTION("rtx.di", bool, enableDiscardEnlargedPixels, true, "");
    RTX_OPTION_ARGS("rtx.di", bool, enableDenoiserConfidence, false, "Whether RTXDI computes a confidence signal that makes ReLAX drop history where direct lighting changes.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx.di", bool, enableDenoiserGradient, true, "Enable gradient calculation, which is used by confidence calculation and GI sample validation. The gradients are only computed while one of the two is on.");
    RTX_OPTION_ARGS("rtx.di", uint32_t, initialSampleCount, 4, "The number of lights randomly selected from the global pool to consider when selecting a light with RTXDI.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.di", uint32_t, spatialSamples, 2, "The number of spatial reuse samples in converged areas.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION_ARGS("rtx.di", uint32_t, disocclusionSamples, 4, "The number of spatial reuse samples in disocclusion areas.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx.di", uint32_t, disocclusionFrames, 8, "");
    RTX_OPTION("rtx.di", uint32_t, gradientFilterPasses, 4, "");
    RTX_OPTION_ARGS("rtx.di", uint32_t, permutationSamplingNthFrame, 0, "Apply permutation sampling when (frameIdx % this == 0), 0 means off.",
                    args.flags = RtxOptionFlags::UserSetting);
    RTX_OPTION("rtx.di", uint32_t, maxHistoryLength, 4, "Maximum age of reservoirs for temporal reuse.");
    RTX_OPTION("rtx.di", float, gradientHitDistanceSensitivity, 10.f, "");
    RTX_OPTION("rtx.di", float, confidenceHistoryLength, 8.f, "");
    RTX_OPTION("rtx.di", float, confidenceGradientPower, 8.f, "");
    RTX_OPTION("rtx.di", float, confidenceGradientScale, 6.f, "");
    RTX_OPTION("rtx.di", float, minimumConfidence, 0.1f, "");
    RTX_OPTION("rtx.di", float, confidenceHitDistanceSensitivity, 300.0f, "");
  };
}
