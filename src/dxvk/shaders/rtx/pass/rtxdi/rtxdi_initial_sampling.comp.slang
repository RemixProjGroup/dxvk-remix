/*
* Copyright (c) 2022-2026, NVIDIA CORPORATION. All rights reserved.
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

//!variant rtxdi_initial_sampling.comp
//!>       RTXDI_NO_PORTALS=0

//!variant rtxdi_initial_sampling_no_portals.comp
//!>       RTXDI_NO_PORTALS=1

// The kernels the default settings bind get a `layers` twin: the variant itself compiles out the BSDF layer code
// (OPAQUE_MATERIAL_BSDF_LAYERS=0) and is bound until a material with layers exists (RtFrameFeatures::bsdfLayers). The other
// kernels carry the layer code always.
//!twin layers OPAQUE_MATERIAL_BSDF_LAYERS=0 *
//!end-variants

#define USE_32BIT_RAY_DIRECTION 1
#define RAB_HAS_CURRENT_GBUFFER 1
#define RAB_HAS_RTXDI_RESERVOIRS 1
#define RTXDI_DEFER_INITIAL_VISIBILITY 1

#include "rtx/pass/common_bindings.slangh"
#include "rtx/pass/rtxdi/rtxdi_reuse_bindings.slangh"

#include "rtx/utility/common.slangh"
#include "rtx/utility/noise.slangh"
#include "rtx/utility/math.slangh"
#include "rtx/utility/texture.slangh"
#include "rtx/utility/sampling.slangh"
#include "rtx/utility/packing.slangh"
#include "rtx/concept/ray/ray.slangh"
#include "rtx/concept/surface/surface.slangh"
#include "rtx/concept/surface_material/surface_material.slangh"
#include "rtx/concept/light/light.slangh"
#include "rtx/algorithm/resolve.slangh"
#include "rtx/algorithm/rtxdi/rtxdi.slangh"
#include "rtx/pass/rtxdi/rtxdi_best_light.slangh"
#include "rtx/pass/rtxdi/rtxdi_distant_lights.slangh"
#include "rtx/pass/sparse_rendering/compact_active_pixels.slangh"

// The pass can be launched over the active-pixel list, which counts groups of the consumer group size.
#if COMPACT_ACTIVE_PIXELS_CONSUMER_GROUP_SIZE_X != 16 || COMPACT_ACTIVE_PIXELS_CONSUMER_GROUP_SIZE_Y != 8
#error "The RTXDI passes run 16x8 groups, which must match COMPACT_ACTIVE_PIXELS_CONSUMER_GROUP_SIZE_X / _Y."
#endif

[shader("compute")]
[numthreads(16, 8, 1)]
void main(int2 threadIndex : SV_DispatchThreadID)
{
  uvec2 remapped;
  const bool isActive = loadLaunchPixelCoordinate(uint2(threadIndex), ActiveLocalPixelCoords, ActivePixelList,
    cb.camera.resolution, cb.sparseRenderingArgs, COMPACT_ACTIVE_PIXELS_LAUNCH_RTXDI_INITIAL, remapped);
  int2 pixelCoordinate = int2(remapped);

  // Inactive pixels are handled by the temporal reuse pass (cheap reprojection or skip).
  if (!isActive)
  {
    return;
  }

  RAB_Surface surface = RAB_GetGBufferSurface(pixelCoordinate, false);
  if (!RAB_IsSurfaceValid(surface))
  {
    return;
  }

  RAB_RandomSamplerState rng = RAB_InitRandomSampler(pixelCoordinate, cb.frameIdx, 2);

  vec2 screenSpaceMotion = PrimaryScreenSpaceMotionVector[pixelCoordinate];
  ivec2 prevPixelCenter = pixelCoordinate + ivec2(screenSpaceMotion.xy);

  uint16_t previousBestLightIndex;
  uint8_t previousBestLightPortalIdx;
  loadPreviousBestLight(rng, prevPixelCenter, previousBestLightIndex, previousBestLightPortalIdx);

  RTXDI_Reservoir state = RTXDI_EmptyReservoir();
  if (cb.lightCount != 0)
  {
    RTXDI_Reservoir distant;
    float distantCombineRandom;
    sampleRandomLights(state, distant, distantCombineRandom, rng, surface, previousBestLightIndex, previousBestLightPortalIdx);

    RTXDI_Reservoir bestLightReservoir = RTXDI_SampleSingleLight(rng, surface, previousBestLightIndex, previousBestLightPortalIdx, false);
    const float bestLightCombineRandom = RAB_GetNextRandom(rng);

    // The shadow rays share one call site, which keeps the pipeline's compile time down.
    // Pass 0 combines the distant candidate, pass 1 the best light, and pass 2 traces the final selection.
    // With rtx.di.distantLightVisibility, a distant candidate or distant best light is traced before it can replace
    // a local light, see rtxdi_distant_lights.slangh.
    bool selectionTraced = false;
    [loop]
    for (uint pass = 0; pass < 3; ++pass)
    {
      RTXDI_Reservoir candidate = pass == 0 ? distant : (pass == 1 ? bestLightReservoir : state);
      bool trace = false;
      if (pass == 0)
      {
        trace = RTXDI_IsValidReservoir(distant) && RTXDI_IsValidReservoir(state);
      }
      else if (pass == 1)
      {
        trace = cb.enableRtxdiDistantLightVisibility && isDistantLight(previousBestLightIndex) &&
          RTXDI_IsValidReservoir(bestLightReservoir) && RTXDI_IsValidReservoir(state);
      }
      else
      {
        trace = cb.enableRtxdiInitialVisibility && !selectionTraced;
      }

      if (trace)
      {
        RTXDI_UpdateSelectedReservoirVisibility(candidate, surface);
      }

      if (pass == 2)
      {
        state = candidate;
        break;
      }

      const float random = pass == 0 ? distantCombineRandom : bestLightCombineRandom;
      if (RTXDI_CombineReservoirs(state, candidate, random, candidate.targetPdf))
      {
        selectionTraced = trace;
      }
    }

    // Random light sampling and best light sampling are separate techniques, so the reservoir is not normalized over
    // their combination.
    state.M = 1;
  }

  RAB_StoreReservoir(state, pixelCoordinate, RTXDI_GetTemporalOutputPage());
}
