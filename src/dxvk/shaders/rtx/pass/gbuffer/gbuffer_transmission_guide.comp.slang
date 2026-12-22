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

#include "rtx/pass/common_binding_indices.h"
#include "rtx/pass/common_bindings.slangh"
#include "rtx/pass/gbuffer/gbuffer_binding_indices.h"
#include "rtx/pass/gbuffer/gbuffer_bindings.slangh"
#include "rtx/concept/ray/ray.slangh"
#include "rtx/algorithm/resolve.h"
#include "rtx/algorithm/geometry_resolver_state.slangh"
#include "rtx/utility/debug_view_helpers.slangh"
#include "rtx/utility/geometry_flags.slangh"

// Runs between PSR Prepare and the transmission PSR pass. That pass replaces the Ray Reconstruction guides (depth, motion
// and normal) of glass and water with those of the surface behind. Where the first surface's normals vary a lot between
// neighboring pixels, each pixel sees a different part of what is behind, so those guides are noise. This pass measures the
// variation as the roughness a specular antialiasing filter would give it, and marks the payloads that keep their guides.

// A split coat PSR pixel sets performPSTR for its kept surface, but stores no transmission PSR payload.
bool hasTransmissionPSRPayload(uint2 pixelCoordinate)
{
  const GeometryFlags geometryFlags = geometryFlagsReadFromGBuffer(pixelCoordinate, SharedFlags);
  return geometryFlags.performPSTR && !(cb.opaqueMaterialArgs.enableSplitCoatPsr && geometryFlags.splitPSR);
}

float firstSurfaceViewZ(uint2 pixelCoordinate)
{
  const float2 uv = (float2(pixelCoordinate) + 0.5f) / float2(cb.camera.resolution);
  const float4 position = mul(cb.camera.projectionToViewJittered,
    float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), PrimaryDepthDLSSRR[pixelCoordinate], 1.0f));
  return position.z / position.w;
}

[shader("compute")]
[numthreads(16, 8, 1)]
void main(uint2 dispatchThreadId : SV_DispatchThreadID)
{
  const uint2 pixelCoordinate = dispatchThreadId;
  if (any(pixelCoordinate >= cb.camera.resolution))
  {
    return;
  }

  const bool showRoughness = cb.debugView == DEBUG_VIEW_PSR_TRANSMISSION_GUIDE_PERCEPTUAL_ROUGHNESS;
  if (showRoughness)
  {
    storeInDebugView(pixelCoordinate, 0.0f);
  }

  if (!hasTransmissionPSRPayload(pixelCoordinate))
  {
    return;
  }

  const float3 normal = PrimaryWorldShadingNormalDLSSRR[pixelCoordinate].xyz;
  const float viewZ = firstSurfaceViewZ(pixelCoordinate);

  // The other pixels of the 2x2 quad, as fine derivatives take them. The sum is |dN/dx|^2 + |dN/dy|^2.
  float normalDifferenceSquaredSum = 0.0f;
  const uint2 neighbors[2] = { pixelCoordinate ^ uint2(1, 0), pixelCoordinate ^ uint2(0, 1) };
  for (uint i = 0; i < 2; ++i)
  {
    const uint2 neighbor = neighbors[i];
    if (any(neighbor >= cb.camera.resolution) || !hasTransmissionPSRPayload(neighbor))
    {
      continue;
    }

    // Another object's surface says nothing about this one's normals.
    if (!(abs(firstSurfaceViewZ(neighbor) - viewZ) <= 0.05f * abs(viewZ)))
    {
      continue;
    }

    const float3 difference = PrimaryWorldShadingNormalDLSSRR[neighbor].xyz - normal;
    normalDifferenceSquaredSum += dot(difference, difference);
  }

  // The isotropic filter of "Improved Geometric Specular Antialiasing" (Tokuyoshi and Kaplanyan 2019, listing 2): the
  // squared roughness added by the normals' variance. The first surface of a PSR ray is a mirror, so nothing else adds to it.
  const float kScreenSpaceVariance = 0.25f;
  const float kMaxKernelRoughnessSquared = 0.18f;
  const float kernelRoughnessSquared =
    min(2.0f * kScreenSpaceVariance * normalDifferenceSquaredSum, kMaxKernelRoughnessSquared);
  const float perceptualRoughness = sqrt(sqrt(kernelRoughnessSquared));

  if (showRoughness)
  {
    storeInDebugView(pixelCoordinate, perceptualRoughness);
  }

  if (perceptualRoughness > push.transmissionGuidePerceptualRoughnessThreshold)
  {
    keepTransmissionPSRFirstSurfaceGuides(pixelCoordinate);
  }
}
