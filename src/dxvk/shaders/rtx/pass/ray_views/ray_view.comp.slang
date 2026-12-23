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

// Draws a ray view over the finished picture: it traces the camera ray of every output pixel again and shows what the
// ray met (documentation/PerformanceTools.md, "The ray views").
// The rays are traced like shadow and bounce rays. The hardware decides opaque triangles and the known parts of
// micromaps, and the shader is asked about everything else.

//!variant ray_view_cost.comp
//!>       RAY_VIEW_COST

//!variant ray_view_cutouts.comp
//!>       RAY_VIEW_CUTOUTS

//!variant ray_view_trees.comp
//!>       RAY_VIEW_TREES

//!end-variants

#include "rtx/pass/common_bindings.slangh"
#include "rtx/pass/instance_definitions.h"
#include "rtx/pass/ray_views/ray_view_args.h"
#include "rtx/utility/debug_view_helpers.slangh"
#include "rtx/utility/texture.slangh"
#include "rtx/utility/packing.slangh"
#include "rtx/utility/color.slangh"
#include "rtx/utility/sampling.slangh"
#include "rtx/concept/ray/ray.slangh"
#include "rtx/concept/surface/surface.slangh"
#include "rtx/concept/surface_material/surface_material.slangh"
#include "rtx/algorithm/resolve.h"
#include "rtx/algorithm/software_omm.slangh"

layout(rgba16f, binding = RAY_VIEW_BINDING_OUTPUT)
RWTexture2D<float4> Output;

layout(binding = RAY_VIEW_BINDING_STATISTICS)
RWStructuredBuffer<uint> Statistics;

#if defined(RAY_VIEW_CUTOUTS) || defined(RAY_VIEW_TREES)
layout(binding = RAY_VIEW_BINDING_SURFACE_TREES)
StructuredBuffer<uint> SurfaceTrees;
#endif

#ifdef RAY_VIEW_CUTOUTS
// How often the rays of this pixel stopped at cutouts with (x) and without (y) a micromap.
static uint2 cutoutStops = uint2(0u, 0u);
#endif

layout(push_constant)
ConstantBuffer<RayViewArgs> viewArgs;

vec3 unpackColor(uint packed)
{
  return vec3(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu) * (1.0f / 255.0f);
}

// Returns whether a candidate stops the ray. Blended surfaces count as solid where they are more than half opaque.
bool isCandidateSolid(Ray ray, RayHitInfo candidate)
{
  if (calculateMaterialType(candidate) != surfaceMaterialTypeOpaque)
  {
    return true;
  }
  const RayInteraction rayInteraction = rayInteractionCreate(ray, candidate);
  const uint surfaceIndex = uint(rayInteraction.surfaceIndex);
  const Surface surface = surfaces[surfaceIndex];
  const SurfaceInteraction surfaceInteraction = surfaceInteractionCreate<SurfaceIgnoreTangents>(surface, rayInteraction, ray, false);
  if (isSurfaceClipped(surface, surfaceInteraction))
  {
    return false;
  }
  const OpaqueSurfaceMaterial material = opaqueSurfaceMaterialCreate(surfaceMaterials[surfaceIndex], true);
  return opaqueSurfaceMaterialInteractionCalcOpacity(material, surface, surfaceInteraction) > 0.5f;
}

#ifdef RAY_VIEW_CUTOUTS

// Counts a candidate that the hardware could not decide, if the surface has holes or soft edges in its texture.
void countCutoutStop(RayHitInfo candidate, uint micromapState)
{
  const uint surfaceIndex = calculateSurfaceIndex(candidate);
  if (calculateMaterialType(candidate) != surfaceMaterialTypeOpaque || surfaces[surfaceIndex].isFullyOpaque)
  {
    return;
  }
  const bool hasMicromap = micromapState != SOFT_OMM_STATE_NONE || (SurfaceTrees[surfaceIndex] & RAY_VIEW_SURFACE_HAS_MICROMAP) != 0u;
  cutoutStops += hasMicromap ? uint2(1u, 0u) : uint2(0u, 1u);
}

#endif

#if defined(RAY_VIEW_CUTOUTS) || defined(RAY_VIEW_TREES)

// Returns how directly the surface at a hit faces the ray, from 0 to 1.
float facingOfHit(Ray ray, RayHitInfo hit)
{
  const RayInteraction rayInteraction = rayInteractionCreate(ray, hit);
  const Surface surface = surfaces[uint(rayInteraction.surfaceIndex)];
  const SurfaceInteraction surfaceInteraction = surfaceInteractionCreate<SurfaceIgnoreTangents>(surface, rayInteraction, ray, false);
  return abs(dot(surfaceInteraction.geometryNormal, ray.direction));
}

#endif

// Finds the nearest solid surface on a ray.
RayHitInfo traceRay(RaytracingAccelerationStructure tlas, Ray ray, uint8_t rayMask, uint rayFlags)
{
  RayQuery<0> rayQuery = RayQuery<0>();
  rayQuery.TraceRayInline(tlas, rayFlags, rayMask, rayToRayDesc(ray));
  while (rayQuery.Proceed())
  {
    if (rayQuery.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
    {
      continue;
    }
    RayHitInfo candidate;
    RAY_HIT_INFO_CREATE_RAY_QUERY_CANDIDATE(candidate, rayQuery)

    // Cards without micromap hardware can look the state up in software, as visibility.slangh does.
    uint micromapState = SOFT_OMM_STATE_NONE;
    if (cb.surfaceSoftOmmTable != 0xFFFFFFFFu && (cb.softOmmFlags & SOFT_OMM_FLAG_VISIBILITY) != 0u)
    {
      micromapState = softOmmCandidateState(candidate, rayQuery.CandidateTriangleBarycentrics(), false);
    }
#ifdef RAY_VIEW_CUTOUTS
    countCutoutStop(candidate, micromapState);
#endif
    if (micromapState == SOFT_OMM_STATE_TRANSPARENT)
    {
      continue;
    }
    if (micromapState == SOFT_OMM_STATE_OPAQUE || isCandidateSolid(ray, candidate))
    {
      rayQuery.CommitNonOpaqueTriangleHit();
    }
  }
  RAY_HIT_INFO_CREATE_RAY_QUERY_COMMITTED(hit, rayQuery)
  return hit;
}

// Creates the ray that leaves a hit in a random direction. The direction is fixed for each pixel, so the view does not flicker.
Ray createBounceRay(Ray ray, RayHitInfo hit, uvec2 pixel)
{
  const RayInteraction rayInteraction = rayInteractionCreate(ray, hit);
  const Surface surface = surfaces[uint(rayInteraction.surfaceIndex)];
  SurfaceInteraction surfaceInteraction = surfaceInteractionCreate<SurfaceIgnoreTangents>(surface, rayInteraction, ray, false);
  if (dot(surfaceInteraction.geometryNormal, ray.direction) > 0.0f)
  {
    surfaceInteraction.geometryNormal = -surfaceInteraction.geometryNormal;
  }

  uint seed = pixel.x * 1973u + pixel.y * 9277u + 26699u;
  seed = (seed ^ 61u) ^ (seed >> 16);
  seed *= 9u;
  seed ^= seed >> 4;
  seed *= 0x27d4eb2du;
  seed ^= seed >> 15;
  const vec2 random = vec2(seed & 0xFFFFu, seed >> 16) * (1.0f / 65536.0f);

  float pdf = 0.0f;
  const vec3 local = calcCosineHemisphereDirectionSample(random, pdf);
  vec3 tangent;
  vec3 bitangent;
  calcOrthonormalBasis(surfaceInteraction.geometryNormal, tangent, bitangent);
  const vec3 direction = normalize(tangent * local.x + bitangent * local.y + surfaceInteraction.geometryNormal * local.z);
  return rayCreateDirection(rayInteraction, surfaceInteraction, ray, direction, false);
}

#ifdef RAY_VIEW_COST

// Reads the cycle counter of the subgroup that runs this pixel.
uint readClock()
{
  const uint2 clock = spirv_asm
  {
    OpCapability ShaderClockKHR;
    OpExtension "SPV_KHR_shader_clock";
    result:$$uint2 = OpReadClockKHR Subgroup;
  };
  return clock.x;
}

vec3 heatColor(float amount)
{
  const float position = saturate(amount) * float(RAY_VIEW_HEAT_COLORS - 1);
  const uint index = min(uint(position), uint(RAY_VIEW_HEAT_COLORS - 2));
  return lerp(unpackColor(viewArgs.colors[index / 4][index % 4]),
              unpackColor(viewArgs.colors[(index + 1) / 4][(index + 1) % 4]), position - float(index));
}

#endif

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint2 threadId : SV_DispatchThreadID)
{
  if (any(threadId >= viewArgs.outputSize))
  {
    return;
  }

  const vec2 screenUV = (vec2(threadId) + 0.5f) / vec2(viewArgs.outputSize);
  const Ray cameraRay = rayCreatePrimary(cb.camera, screenUV, cb.screenSpacePixelSpreadHalfAngle, false);
  uint8_t cameraMask = OBJECT_MASK_ALL | OBJECT_MASK_VIEWMODEL | OBJECT_MASK_PLAYER_MODEL_VIRTUAL;
  if (cb.enablePlayerModelInPrimarySpace)
  {
    cameraMask |= OBJECT_MASK_PLAYER_MODEL;
  }
  const uint cameraFlags = cb.startInMediumMaterialIndex != SURFACE_INDEX_INVALID ? RAY_FLAG_NONE : RAY_FLAG_CULL_BACK_FACING_TRIANGLES;
  const uint bounceFlags = cb.enableCullingSecondaryRays ? RAY_FLAG_CULL_BACK_FACING_TRIANGLES : RAY_FLAG_NONE;
  const bool traceBounce = (viewArgs.flags & RAY_VIEW_FLAG_BOUNCE) != 0u;

  vec3 color = vec3(0.0f);

#ifdef RAY_VIEW_COST
  uint start = readClock();
  const RayHitInfo hit = traceRay(topLevelAS, cameraRay, cameraMask, cameraFlags);

  // Smoke, sparks and other surfaces without a fixed order are in a tree of their own.
  Ray particleRay = cameraRay;
  if (hit.hasHit)
  {
    particleRay.tMax = hit.hitDistance;
  }
  const RayHitInfo particleHit = traceRay(unorderedTLAS, particleRay,
    uint8_t(OBJECT_MASK_UNORDERED_ALL_GEOMETRY | (cameraMask & OBJECT_MASK_ALL_DYNAMIC)), RAY_FLAG_CULL_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES);
  uint cycles = readClock() - start;

  if (traceBounce && hit.hasHit)
  {
    const Ray bounceRay = createBounceRay(cameraRay, hit, threadId);
    start = readClock();
    const RayHitInfo bounceHit = traceRay(topLevelAS, bounceRay, uint8_t(OBJECT_MASK_ALL), bounceFlags);
    cycles += readClock() - start;
    // Keeps the compiler from dropping the traces, whose hits nothing else reads. A distance is never negative.
    cycles += (bounceHit.hasHit && bounceHit.hitDistance < 0.0f) ? 1u : 0u;
  }
  cycles += (particleHit.hasHit && particleHit.hitDistance < 0.0f) ? 1u : 0u;

  color = heatColor(float(cycles) * viewArgs.inverseScaleEnd);
  const uint bucket = min(uint(log2(float(max(cycles, 1u))) * float(RAY_VIEW_COST_BUCKETS_PER_OCTAVE)), uint(RAY_VIEW_STATISTICS_SLOTS - 1));
  InterlockedAdd(Statistics[bucket], 1u);
#endif

#ifdef RAY_VIEW_CUTOUTS
  const RayHitInfo hit = traceRay(topLevelAS, cameraRay, cameraMask, cameraFlags);
  if (traceBounce && hit.hasHit)
  {
    traceRay(topLevelAS, createBounceRay(cameraRay, hit, threadId), uint8_t(OBJECT_MASK_ALL), bounceFlags);
  }

  const uint stops = min(cutoutStops.x + cutoutStops.y, uint(RAY_VIEW_MAX_COUNTED_STOPS));
  if (stops != 0u)
  {
    // The kind with more stops gives the color, and the number of stops the brightness.
    const vec3 fullColor = unpackColor(viewArgs.colors[0][cutoutStops.y >= cutoutStops.x ? 1 : 0]);
    color = fullColor * lerp(RAY_VIEW_FEWEST_STOPS_BRIGHTNESS, 1.0f, saturate(float(stops - 1u) * viewArgs.inverseScaleEnd));
  }
  else if (hit.hasHit)
  {
    // Dim shapes, to find the way in the picture.
    color = vec3(0.04f + 0.1f * facingOfHit(cameraRay, hit));
  }

  const uint stopsWithout = min(cutoutStops.y, stops);
  InterlockedAdd(Statistics[RAY_VIEW_CUTOUTS_RAYS], 1u);
  if (stops != 0u)
  {
    InterlockedAdd(Statistics[RAY_VIEW_CUTOUTS_STOPS_WITH_MICROMAP], stops - stopsWithout);
    InterlockedAdd(Statistics[RAY_VIEW_CUTOUTS_STOPS_WITHOUT_MICROMAP], stopsWithout);
    InterlockedAdd(Statistics[RAY_VIEW_CUTOUTS_RAYS_WITHOUT_MICROMAP], stopsWithout != 0u ? 1u : 0u);
  }
#endif

#ifdef RAY_VIEW_TREES
  const RayHitInfo hit = traceRay(topLevelAS, cameraRay, cameraMask, cameraFlags);
  uint kind = RAY_VIEW_TREE_KINDS;
  if (hit.hasHit)
  {
    const uint tree = SurfaceTrees[calculateSurfaceIndex(hit)];
    kind = (tree >> RAY_VIEW_SURFACE_KIND_SHIFT) & RAY_VIEW_SURFACE_KIND_MASK;
    const float shade = lerp(0.6f, 1.0f, float(tree >> RAY_VIEW_SURFACE_SHADE_SHIFT) * (1.0f / 65535.0f));
    color = unpackColor(viewArgs.colors[kind / 4][kind % 4]) * shade * lerp(0.4f, 1.0f, facingOfHit(cameraRay, hit));
  }
  InterlockedAdd(Statistics[kind], 1u);
#endif

  if ((viewArgs.flags & RAY_VIEW_FLAG_LINEAR_OUTPUT) != 0u)
  {
    color = gammaToLinear(color);
  }
  Output[threadId] = vec4(color, 1.0f);
}
