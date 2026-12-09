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

// Bakes the gobos of the lights that light the NUMOS haze into its light shaping atlas (numos::FrameInputs::
// lightShapingAtlas), one layer per light, with Remix's own gobo functions, so the haze and the surfaces read
// the same pattern. A layer maps directions in the light's cone frame: x along the job's tangent, y along
// cross(axis, tangent), each as tan(angle) over tan(cone half-angle), onto [-1, 1].

#include "rtx/pass/common_binding_indices.h"
#include "rtx/pass/common_bindings.slangh"
#include "rtx/pass/numos/haze_shaping_bake_indices.h"
#include "rtx/pass/raytrace_args.h"

#include "rtx/utility/math.slangh"
#include "rtx/utility/common.slangh"
#include "rtx/utility/packing.slangh"
#include "rtx/concept/camera/camera.slangh"
#include "rtx/concept/light/light.slangh"

layout(binding = HAZE_SHAPING_BAKE_BINDING_JOBS)
StructuredBuffer<HazeShapingBakeJob> HazeShapingBakeJobs;

layout(binding = HAZE_SHAPING_BAKE_BINDING_ATLAS_OUTPUT)
RWTexture2DArray<float4> HazeShapingAtlas;

layout(push_constant)
ConstantBuffer<HazeShapingBakeArgs> bakeArgs;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 threadId : SV_DispatchThreadID)
{
  if (threadId.x >= bakeArgs.size || threadId.y >= bakeArgs.size || threadId.z >= bakeArgs.jobCount)
  {
    return;
  }

  const HazeShapingBakeJob job = HazeShapingBakeJobs[threadId.z];
  const DecodedPolymorphicLight decoded = decodePolymorphicLight(lights[job.lightIndex]);
  vec3 color = vec3(1.0f);

  if (uint(decoded.polymorphicType) == uint(lightTypeSphere))
  {
    const SphereLight sphereLight = sphereLightCreate(decoded);

    if (sphereLight.gobo.enabled && sphereLight.gobo.strength > 0.0f)
    {
      const vec3 axis = sphereLight.shaping.primaryAxis;
      const vec3 tangent = job.tangent;
      const vec3 bitangent = cross(axis, tangent);
      // The texel's direction at unit distance along the axis.
      const vec2 cell = (vec2(threadId.xy) + 0.5f) / float(bakeArgs.size) * 2.0f - 1.0f;
      const vec2 slope = cell * job.tanHalfAngle;
      const vec3 lightToPosition = axis + slope.x * tangent + slope.y * bitangent;

      // Note: The gobo filter sizes its footprint from the camera distance to the receiver and the froxel spread.
      // The receiver is placed so that the footprint is one atlas texel: the atlas's own mips take it from there.
      const float texelSlope = 2.0f * job.tanHalfAngle / float(bakeArgs.size);
      const float froxelSpread = cb.screenSpacePixelSpreadHalfAngle * float(cb.camera.resolution.y) *
        cb.volumeArgs.inverseFroxelGridDimensions.y;
      const float receiverDistance = froxelSpread > 0.0f ? texelSlope / (2.0f * froxelSpread) : 0.0f;
      const vec3 receiverPosition = cameraGetWorldPosition(cb.camera) + vec3(receiverDistance, 0.0f, 0.0f);

      LightGoboReceiver receiver;
      receiver.normal = vec3(0.0f);
      receiver.isVolume = true;

      const vec3 pattern = lightGoboCalcPattern(
        sphereLight.gobo, axis, lightToPosition, sphereLight.radius, receiverPosition, receiver);
      color = lerp(vec3(1.0f), pattern, sphereLight.gobo.strength);
    }
  }

  HazeShapingAtlas[threadId] = vec4(color, 1.0f);
}
