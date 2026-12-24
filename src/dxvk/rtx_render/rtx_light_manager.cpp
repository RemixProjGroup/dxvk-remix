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
#include <vector>
#include <cmath>
#include <cassert>
#include <algorithm>
#include <cstring>
#include <limits>

#include "rtx_fork_hooks.h"
#include "rtx_light_manager.h"
#include "rtx_asset_replacer.h"
#include "rtx_context.h"
#include "rtx_light_utils.h"
#include "rtx_lights_data.h"
#include "rtx_scene_manager.h"
#include "rtx_options.h"
#include "rtx_render_origin.h"
#include "rtx_utils.h"

#include "rtx/pass/common_binding_indices.h"
#include "rtx/pass/raytrace_args.h"
#include "math.h"
#include "rtx_light_utils.h"
#include "rtx_lights.h"
#include "rtx_intersection_test.h"
#include "rtx_resources.h"
#include "rtx_sparse_rendering.h"
#include "rtx_texture_manager.h"

/*  Light Manager (blurb)
* 
* There are 3 main types of lights we are heuristically detecting:
* 
*   A) Long-lived, static lights
*     - Typically used for scene/level lighting
*     - Many used to light up a level
*     - Many are "fill" lighting, to show/guide the player
* 
*   B) Short-lived, static lights
*     - Typically, FX lights
*     - e.g. gun muzzle flash
* 
*   C) Dynamic lights
*     - Lights that are moving with some object
*     - e.g. car lights, flash light
* 
*   For all lights, hardware limitations in the fixed-function era meant only a  handful of 
*   these lights can be enabled at any given time (max was 8 lights total back in the day).
*   
*   Many games will try to optimize and prioritize for these 8 available lights (and in many
*   cases use less for performance reasons).  That means, lights can be observed turning on
*   and off as the player moves through a level, to balance the more important (which in raster
*   means, closest) lights.
* 
*   How do we classify each light?
* 
*     A) Long-lived lights are those which haven't moved for 'getNumFramesToPutLightsToSleep' frames.
* 
*     B) A short-lived light is one which has not been seen for 'numFramesToKeepLights' frames, and before it can be put to sleep.
* 
*     C) Any light which moves, is defined as a dynamic light.
*/

namespace dxvk {

  // Note: This must be done as currently every other light index is valid, so this invalid index is the only one that can be used
  // to represent something such as a new light index.
  static_assert(LIGHT_INDEX_INVALID == kNewLightIdx, "New light index must match invalid light sentinel value");

  LightManager::LightManager(DxvkDevice* device)
    : CommonDeviceObject(device) {
  }

  LightManager::~LightManager() {
  }

  void LightManager::clear() {
    m_lights.clear();
    m_linearizedLights.clear();

    std::lock_guard<std::mutex> lock(m_lightUIMutex);
    m_lightDebugSnapshot.clear();
  }

  void LightManager::clearFromUIThread() {
    m_clearRequested.store(true);
  }

  void LightManager::garbageCollectionInternal() {
    const uint32_t currentFrame = m_device->getCurrentFrameId();
    const uint32_t framesToKeep = RtxOptions::numFramesToKeepLights();
    const uint32_t framesToSleep = RtxOptions::getNumFramesToPutLightsToSleep();

    for (auto it = m_lights.begin(); it != m_lights.end();) {
      const RtLight& light = it->second;
      if (light.isMarkedForGarbageCollection()) {
        it = m_lights.erase(it);
        continue;
      }
      const uint32_t frameLastTouched = light.getFrameLastTouched();
      if (!RtxOptions::AntiCulling::isLightAntiCullingEnabled() || // It's always True if anti-culling is disabled
          (light.getIsInsideFrustum() ||
           frameLastTouched + RtxOptions::AntiCulling::Light::numFramesToExtendLightLifetime() <= currentFrame)) {
        if (light.isDynamic || suppressLightKeeping()) {
          if (light.getFrameLastTouched() < currentFrame) {
            it = m_lights.erase(it);
            continue;
          }
        } else if ((light.isStaticCount < framesToSleep ||
                    (m_keptCutFrame != ~0u && frameLastTouched < m_keptCutFrame)) &&
                   (frameLastTouched + framesToKeep) <= currentFrame) {
          it = m_lights.erase(it);
          continue;
        }
      }
      ++it;
    }

    for (auto it = m_externallyTrackedLights.begin(); it != m_externallyTrackedLights.end();) {
      RtLight& light = it->second;
      if (light.isMarkedForGarbageCollection()) {
        it = m_externallyTrackedLights.erase(it);
      } else {
        ++it;
      }
    }
  }

  void LightManager::garbageCollection(RtCamera& camera) {
    if (RtxOptions::AntiCulling::isLightAntiCullingEnabled()) {
      cFrustum& cameraLightAntiCullingFrustum = camera.getLightAntiCullingFrustum();
      for (auto& [lightHash, rtLight] : getLightTable()) {
        bool isLightInsideFrustum = true;

        // We have 3 situations for a light Anti-Culling:
        // 1. Game Light: We only need to check sphere light (directional light will not be culled)
        // 2. Light replaces original light: Same as 1, we only need to care about light that the ORIGINAL type is sphere
        // 3. Light replaces mesh: Do the same as Object Anti-Culling for the original mesh
        switch (rtLight.getLightAntiCullingType()) {
        case RtLightAntiCullingType::GameLight:
          isLightInsideFrustum = sphereIntersectsFrustum(
            cameraLightAntiCullingFrustum, rtLight.getSphereLightReplacementOriginalPosition(), rtLight.getSphereLightReplacementOriginalRadius());
          break;
        case RtLightAntiCullingType::MeshReplacement:
          // Do Object-Anti-Culling if current light replaces original mesh
          if (RtxOptions::needsMeshBoundingBox()) {
            const AxisAlignedBoundingBox& boundingBox = rtLight.getMeshReplacementBoundingBox();
            const Matrix4 objectToView = camera.getWorldToView(false) * rtLight.getMeshReplacementTransform();
            isLightInsideFrustum = boundingBoxIntersectsFrustumSAT((RtCamera&)camera, boundingBox.minPos, boundingBox.maxPos, objectToView, false);
          }
          break;
        case RtLightAntiCullingType::Ignore:
          break;
        }

        if (isLightInsideFrustum) {
          rtLight.markAsInsideFrustum();
        } else {
          rtLight.markAsOutsideFrustum();
        }
      }
    }

    garbageCollectionInternal();
  }

  void LightManager::dynamicLightMatching() {
    ScopedCpuProfileZone();
    // Try match up any stragglers now we have the full light list this frame.
    for (auto it = m_lights.cbegin(); it != m_lights.cend(); ) {
      const RtLight& light = it->second;
      // Only looking for instances of dynamic lights that have been updated on the previous frame
      if (light.getFrameLastTouched() + 1 != m_device->getCurrentFrameId()) {
        ++it;
        continue;
      }
      // Only interested in updating lights that have been around a while, this implicitly avoids searching for new lights that have been updated.
      if (light.getBufferIdx() == kNewLightIdx) {
        ++it;
        continue;
      }

      float currentSimilarity = -1.f;
      // Note: Using an iterator for the found similar light is safe here because the m_lights map will not change between where
      // it is found and where it is accessed.
      std::optional<decltype(m_lights)::iterator> similarLight;
      for (auto similarLightIterator = m_lights.begin(); similarLightIterator != m_lights.end(); ++similarLightIterator) {
        const RtLight& newLight = similarLightIterator->second;
        // Skip comparing to old lights, this check implicitly avoids comparing the exact same light.
        if (newLight.getBufferIdx() != kNewLightIdx)
          continue;

        const float similarity = isSimilar(light, newLight, RtxOptions::uniqueObjectDistance());
        // Update the cached light if it's similar.
        if (similarity > currentSimilarity) {
          similarLight = similarLightIterator;
          currentSimilarity = similarity;
        }
      }

      if (currentSimilarity >= 0 && similarLight.has_value()) {
        // This is a dynamic light!
        RtLight& dynamicLight = (*similarLight)->second;
        dynamicLight.isDynamic = true;

        // This is the same light, so update our new light
        updateLight(light, dynamicLight);

        // Remove the previous frames version
        it = m_lights.erase(it);
      } else {
        ++it;
      }
    }
  }

  void LightManager::prepareSceneData(Rc<DxvkContext> ctx, CameraManager const& cameraManager) {
    ScopedCpuProfileZone();

    // A clear requested by the light settings UI also resets the fallback light, so its new settings take effect.
    if (m_clearRequested.exchange(false)) {
      m_lights.clear();
      m_linearizedLights.clear();
      m_fallbackLight.reset();
    }

    // Ensure external light updates/removals are applied before we linearize and draw UI
    fork_hooks::flushPendingLightMutations(*this);
    resolveExternalLightReplacements();
    // Note: Early outing in this function (via returns) should be done carefully (or not at all ideally) as it may skip important
    // logic such as swapping the current/previous frame light buffer, updating light count information or allocating/updating the
    // light buffer which may cause issues in some cases (or rather already has, which is why this warning exists).

    // Create or remove a fallback light depending on if any lights are present in the game and the fallback light mode

    const auto mode = fallbackLightMode();

    const bool noLightsPresent = m_lights.empty() && m_externallyTrackedLights.empty() && m_externalActiveLightList.empty();

    if (
      mode == FallbackLightMode::Always ||
      (mode == FallbackLightMode::NoLightsPresent && noLightsPresent)
    ) {
      auto const& mainCamera = cameraManager.getMainCamera();
      const auto oldFallbackLightPresent = m_fallbackLight.has_value();

      const auto type = fallbackLightType();

      if (type == FallbackLightType::Distant) {
        // Note: Distant light does not need to be dynamic, do not recreate every frame.
        if (!oldFallbackLightPresent || s_fallbackLightDirty) {
          // Create the Distant Fallback Light
          const auto oldDirectionalLightBufferIndex = oldFallbackLightPresent ? m_fallbackLight->getBufferIdx() : 0;
          const auto oldDirectionalLightIdentity = oldFallbackLightPresent ? m_fallbackLight->getStableIdentity() : kInvalidLightIdentity;

          s_fallbackLightDirty = false;
          m_fallbackLight.emplace(RtDistantLight(
            // Note: Distant light direction must be normalized, but a non-normalized direction is provided as an option.
            normalize(fallbackLightDirection()),
            fallbackLightAngle() * kDegreesToRadians / 2.0f,
            fallbackLightRadiance(),
            fallbackLightVolumetricRadianceScale()
          ));

          if (oldFallbackLightPresent) {
            // Note: Carry buffer index over from previous frame if the fallback light was present on the last frame.
            m_fallbackLight->setBufferIdx(oldDirectionalLightBufferIndex);
            m_fallbackLight->setStableIdentity(oldDirectionalLightIdentity);
          }
        }
      } else if (type == FallbackLightType::Sphere) {
        // Create the Sphere Fallback Light

        // sphere light is always recreated every frame, so we can reset the dirty flag
        s_fallbackLightDirty = false;

        const auto oldSphereLightBufferIndex = oldFallbackLightPresent ? m_fallbackLight->getBufferIdx() : 0;
        const auto oldSphereLightIdentity = oldFallbackLightPresent ? m_fallbackLight->getStableIdentity() : kInvalidLightIdentity;

        const auto enableFallback = enableFallbackLightShaping();

        const bool shapingEnabled = enableFallback;
        Vector3 primaryAxis = Vector3(0.0f, 0.0f, 1.0f);
        float cosConeAngle = 0.0f;
        float coneSoftness = 0.0f;
        float focusExponent = 0.0f;

        if (enableFallback) {
          if (enableFallbackLightViewPrimaryAxis()) {
            primaryAxis = mainCamera.getDirection();
          } else {
            // Note: Must normalize the fallback light's primary axis as it is specified by options or ImGui and has
            // no hard requirement to be normalized.
            primaryAxis = safeNormalize(fallbackLightPrimaryAxis(), Vector3(0.0f, 0.0f, 1.0f));
          }

          cosConeAngle = std::cos(fallbackLightConeAngle() * kDegreesToRadians);
          coneSoftness = fallbackLightConeSoftness();
          focusExponent = fallbackLightFocusExponent();
        }

        // Note: Will be recreated every frame due to the need to be dynamic. Not super effecient but this is only
        // a one-off use case for debugging so performance is not super important here.
        m_fallbackLight.emplace(RtSphereLight(
          mainCamera.getPosition() + fallbackLightPositionOffset(),
          fallbackLightRadiance(),
          fallbackLightRadius(),
          RtLightShaping(shapingEnabled, primaryAxis, cosConeAngle, coneSoftness, focusExponent),
          fallbackLightVolumetricRadianceScale()
        ));

        // Update light dynamic properties

        // Note: Sphere fallback lights are dynamic due to following the camera position.
        m_fallbackLight->isDynamic = true;

        if (oldFallbackLightPresent) {
          // Note: Carry buffer index over from previous frame if the fallback light was present on the last frame.
          m_fallbackLight->setBufferIdx(oldSphereLightBufferIndex);
          m_fallbackLight->setStableIdentity(oldSphereLightIdentity);
        }
      }
    } else if (
      (mode == FallbackLightMode::Never) ||
      (mode == FallbackLightMode::NoLightsPresent && !noLightsPresent)
    ) {
      if (m_fallbackLight.has_value()) {
        m_fallbackLight.reset();
      }
    }

    // Light buffer
    const uint32_t previousLightActiveCount = m_currentActiveLightCount;
    m_currentActiveLightCount = 0;

    std::swap(m_lightBuffer, m_previousLightBuffer);
    ++m_lightPrepSerial;
    m_previousLightBufferTextureGeneration = m_lightBufferTextureGeneration;
    m_lightBufferTextureGeneration = device()->getCommon()->getTextureManager().getTextureCacheGeneration();

    // Linearize the light list
    // Note: This is done rather than just iterating over the light list twice mostly so that the fallback light
    // can be processed like all other lights without complex logic at the cost of potentially more computational
    // cost, but it might actually work out in favor of performance since unordered map traversal done redundantly
    // may be more expensive than simple vector traversal on the linearized list.
    
    m_linearizedLights.clear();

    if (m_fallbackLight) {
      m_linearizedLights.emplace_back(&*m_fallbackLight);
    }

    for (auto&& pair : m_lights) {
      RtLight& light = pair.second;

      m_linearizedLights.emplace_back(&light);
    }

    for (auto&& pair : m_externallyTrackedLights) {
      m_linearizedLights.emplace_back(&pair.second);
    }

    // The slot mapping only covers the lights of the previous frame, so an API light that does not render this frame gives up its slot.
    if (m_externalActiveLightList.size() != m_externalLights.size() || !m_externalLightReplacements.empty()) {
      for (auto&& [handle, light] : m_externalLights) {
        if (m_externalActiveLightList.count(handle) == 0 || m_externalLightReplacements.count(handle) != 0) {
          light.setBufferIdx(kNewLightIdx);
        }
      }
      for (auto&& [handle, replacement] : m_externalLightReplacements) {
        if (m_externalActiveLightList.count(handle) == 0) {
          for (RtLight& light : replacement.lights) {
            light.setBufferIdx(kNewLightIdx);
          }
        }
      }
    }

    m_externalLightsReplaced = 0;
    for (auto& handle : m_externalActiveLightList) {
      auto found = m_externalLights.find(handle);
      if (found == m_externalLights.end()) {
        continue;
      }
      if (!m_externalLightReplacements.empty()) {
        auto replaced = m_externalLightReplacements.find(handle);
        if (replaced != m_externalLightReplacements.end()) {
          for (RtLight& light : replaced->second.lights) {
            m_linearizedLights.emplace_back(&light);
          }
          ++m_externalLightsReplaced;
          continue;
        }
      }
      m_linearizedLights.emplace_back(&found->second);
    }

    // Count the active light of each type

    m_lightTypeRanges.fill(LightRange {});
    for (auto&& linearizedLight : m_linearizedLights) {
      const RtLight& light = *linearizedLight;

      if (light.getColorAndIntensity().w <= 0) {
        continue;
      }

      ++m_lightTypeRanges[static_cast<uint32_t>(light.getType())].count;
      ++m_currentActiveLightCount;

      // Note: Highest light index reserved for the invalid index sentinel.
      if (m_currentActiveLightCount == LIGHT_INDEX_INVALID) {
        ONCE(Logger::info(str::format("[RTX-Compatibility-Info] Raytracing support more than 65535 lights currently, skipping some lights for now.")));
        break;
      }
    }

    // Arrange the ligth ranges of each types sequentially in the buffer, reset the counts

    uint offset = 0;
    for (uint lightType = 0; lightType < lightTypeCount; ++lightType) {
      LightRange& range = m_lightTypeRanges[lightType];
      range.offset = offset;
      offset += range.count;
      range.count = 0;
    }

    assert(offset == m_currentActiveLightCount);
    uint32_t lightsWritten = 0;

    const size_t lightsGPUSize = m_currentActiveLightCount * kLightGPUSize;
    const uint32_t lightMappingBufferEntries = m_currentActiveLightCount + previousLightActiveCount;

    // Resize persistent data buffers
    // Note: std::vector::shrink_to_fit may potentially be useful to call on these buffers in the future if the new desired size is much smaller
    // than the reserved capacity if support for many more lights than 2^16 is desired to allow reclaiming of some memory. For now though this
    // is not an issue and the buffers are allowed to keep whatever capacity they have allocated between calls for the sake of performance.

    // With the same layout for the last three uploads, every light keeps its slot,
    // so the CPU copy is still valid and only changed slots need writing.
    // The buffer being written was last written two uploads ago, so a slot changed in this or the previous upload is written.
    // Uploads are counted by m_lightPrepSerial, not by frame id, because frames can skip this function.
    XXH3_state_t* layoutState = XXH3_createState();
    XXH3_64bits_reset(layoutState);
    for (const RtLight* light : m_linearizedLights) {
      struct { const RtLight* light; uint32_t type; uint32_t active; } item { light, uint32_t(light->getType()),
                                                                              light->getColorAndIntensity().w > 0 ? 1u : 0u };
      XXH3_64bits_update(layoutState, &item, sizeof(item));
    }
    const uint64_t layoutHash = XXH3_64bits_digest(layoutState);
    XXH3_freeState(layoutState);
    if (layoutHash == m_lightLayoutHash && m_currentActiveLightCount == m_lightLayoutCount) {
      ++m_lightLayoutStableFrames;
    } else {
      m_lightLayoutStableFrames = 0;
    }
    m_lightLayoutHash = layoutHash;
    m_lightLayoutCount = m_currentActiveLightCount;
    const bool incrementalLights = m_lightLayoutStableFrames >= 2 && m_lightsGPUData.size() == lightsGPUSize &&
      m_lightBuffer != nullptr && m_lightBuffer->info().size >= align(lightsGPUSize, kBufferAlignment);
    m_lightSlotChangedSerial.resize(m_currentActiveLightCount, m_lightPrepSerial);

    m_lightsGPUData.resize(lightsGPUSize);
    if (!incrementalLights) {
      memset(m_lightsGPUData.data(), 0xff, sizeof(char)* m_lightsGPUData.size());
    }
    m_lightMappingData.resize(lightMappingBufferEntries);

    // Clear all slots to new light
    memset(m_lightMappingData.data(), kNewLightIdx, sizeof(uint16_t) * m_lightMappingData.size());

    const bool buildLightIdentityTable =
      SparseRendering::isEnabledByOptions() && !SparseRendering::Options::enableRtxdiReuseForInactivePixels();

    // Section A [0, N) maps current light index to light identity; 
    // section B [N, 2N) is sorted by identity for the GPU's identity->index binary search. 
    // Zero-initialised so any unused slot holds the "no identity" value (0).
    if (buildLightIdentityTable) {
      m_lightIdentityData.assign(static_cast<size_t>(m_currentActiveLightCount) * 2, LightIdentityGpuEntry {});
    } else {
      m_lightIdentityData.clear();
    }

    m_animatedGoboLights.clear();
    const RtCamera& mainCamera = cameraManager.getMainCamera();
    const Vector3 cameraPosition = mainCamera.getPosition();

    // Note: The handedness is kept while the main camera is missing, as in menus and loading screens.
    if (cameraManager.isCameraValid(CameraType::Main)) {
      const int handedness = LightUtils::getWorldHandedness(mainCamera.getWorldToView(false), mainCamera.getViewToProjection(false));
      if (handedness != 0) {
        m_isWorldLeftHanded = handedness > 0;
      }
    }

    // Write the light data into the previously allocated ranges
    for (auto&& linearizedLight : m_linearizedLights) {
      RtLight& light = *linearizedLight;

      if (light.getColorAndIntensity().w > 0 && lightsWritten < m_currentActiveLightCount) {
        if (light.getStableIdentity() == kInvalidLightIdentity) {
          light.setStableIdentity(allocateLightIdentity());
        }

        // Find the buffer location for this light
        LightRange& range = m_lightTypeRanges[static_cast<uint32_t>(light.getType())];
        uint32_t newBufferIdx = range.offset + range.count;
        ++range.count;

        // RTXDI needs a mapping from previous light idx to current (to deal with light list reordering)
        assert(light.getBufferIdx() == kNewLightIdx || light.getBufferIdx() < previousLightActiveCount);
        if (light.getBufferIdx() < previousLightActiveCount) {
          m_lightMappingData[m_currentActiveLightCount + light.getBufferIdx()] = (uint16_t)newBufferIdx;
        }

        // Also a mapping from current light idx to previous (for unbiased resampling)
        m_lightMappingData[newBufferIdx] = light.getBufferIdx();

        // Record this light's stable identity indexed by its current buffer position (section A).
        // This lets a reservoir recover the light after renumbering, regardless of its age or
        // changes to the light's transform and other properties.
        if (buildLightIdentityTable) {
          m_lightIdentityData[newBufferIdx].identity = light.getStableIdentity();
          m_lightIdentityData[newBufferIdx].index = newBufferIdx;
        }

        // Prepare data for GPU
        size_t dataOffset = newBufferIdx * kLightGPUSize;
        assert(dataOffset < lightsGPUSize);
        if (incrementalLights) {
          // Padding is not written in release builds, so it is filled the same way as the full path's memset.
          unsigned char scratch[kLightGPUSize];
          std::memset(scratch, 0xff, kLightGPUSize);
          size_t scratchOffset = 0;
          light.writeGPUData(scratch, scratchOffset, m_isWorldLeftHanded);
          if (std::memcmp(scratch, m_lightsGPUData.data() + dataOffset, kLightGPUSize) != 0) {
            std::memcpy(m_lightsGPUData.data() + dataOffset, scratch, kLightGPUSize);
            m_lightSlotChangedSerial[newBufferIdx] = m_lightPrepSerial;
          }
        } else {
          light.writeGPUData(m_lightsGPUData.data(), dataOffset, m_isWorldLeftHanded);
          if (newBufferIdx < m_lightSlotChangedSerial.size()) {
            m_lightSlotChangedSerial[newBufferIdx] = m_lightPrepSerial;
          }
        }

        // Note: Volumetric lighting keeps a short history in the cones of these lights, see documentation/LightGobos.md.
        if (light.getGobo() != nullptr && light.getVolumetricRadianceScale() > 0.0f && light.isGoboAnimated()) {
          m_animatedGoboLights.emplace_back(lengthSqr(light.getPosition() - cameraPosition), newBufferIdx);
        }

        // Update the position in buffer for next frame
        light.setBufferIdx(newBufferIdx);

        // Guard against overflowing the light buffer, in case the light counting loop above terminated early
        ++lightsWritten;
      } else {
        // This light is either disabled or didn't fit into the buffer, so set its buffer index to invalid.
        light.setBufferIdx(kNewLightIdx);
      }
    }

    if (m_animatedGoboLights.size() > lightGoboAnimatedLightCapacity) {
      const auto nearestEnd = m_animatedGoboLights.begin() + lightGoboAnimatedLightCapacity;
      std::nth_element(m_animatedGoboLights.begin(), nearestEnd, m_animatedGoboLights.end());
      m_animatedGoboLights.resize(lightGoboAnimatedLightCapacity);
    }

    // Build the sorted section (B) of the identity table from section (A) so the GPU can map a
    // reservoir's stored identity back to its current index via binary search.
    if (buildLightIdentityTable && m_currentActiveLightCount > 0) {
      std::copy_n(m_lightIdentityData.begin(), m_currentActiveLightCount,
                  m_lightIdentityData.begin() + m_currentActiveLightCount);
      std::sort(m_lightIdentityData.begin() + m_currentActiveLightCount, m_lightIdentityData.end(),
                [](const LightIdentityGpuEntry& a, const LightIdentityGpuEntry& b) {
                  return a.identity < b.identity;
                });
    }

    // Allocate the light buffer and copy its contents from host to device memory
    DxvkBufferCreateInfo info;
    info.usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
    info.access = VK_ACCESS_TRANSFER_WRITE_BIT;
    info.size = align(lightsGPUSize, kBufferAlignment);

    // Note: Only allocating the light buffer here, not the previous light buffer as on the first frame it is fine for it to be null as
    // no previous frame light indices can possibly exist (and thus nothing in the shader should be trying to access it). On the next frame
    // after the light buffer and previous light buffer are swapped, this code will allocate another buffer and the process will continue
    // fine swapping back and forth from that point onwards.
    if (info.size > 0 && (m_lightBuffer == nullptr || info.size > m_lightBuffer->info().size)) {
      m_lightBuffer = m_device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Light Buffer");
    }

    info.size = align(lightMappingBufferEntries * sizeof(uint16_t), kBufferAlignment);
    if (info.size > 0 && (m_lightMappingBuffer == nullptr || info.size > m_lightMappingBuffer->info().size)) {
      m_lightMappingBuffer = m_device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Light Mapping Buffer");
    }

    info.size = align(m_lightIdentityData.size() * sizeof(LightIdentityGpuEntry), kBufferAlignment);
    if (info.size > 0 && (m_lightIdentityBuffer == nullptr || info.size > m_lightIdentityBuffer->info().size)) {
      m_lightIdentityBuffer = m_device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Light Identity Buffer");
    }
    
    if (!m_lightsGPUData.empty()) {
      bool written = false;
      if (incrementalLights) {
        // Slots changed in this or the previous upload are written in contiguous runs.
        // Past a few dozen runs, one full write is cheaper.
        std::vector<std::pair<uint32_t, uint32_t>> runs;
        uint32_t slots = 0;
        for (uint32_t i = 0; i < m_currentActiveLightCount && runs.size() <= 64; ++i) {
          if (m_lightPrepSerial - m_lightSlotChangedSerial[i] > 1) {
            continue;
          }
          if (!runs.empty() && runs.back().first + runs.back().second == i) {
            ++runs.back().second;
          } else {
            runs.emplace_back(i, 1u);
          }
          ++slots;
        }
        if (runs.size() <= 64) {
          for (const auto& [first, count] : runs) {
            ctx->writeToBuffer(m_lightBuffer, size_t(first) * kLightGPUSize, size_t(count) * kLightGPUSize,
                               m_lightsGPUData.data() + size_t(first) * kLightGPUSize);
          }
          m_lightSlotsUploaded = slots;
          written = true;
        }
      }
      if (!written) {
        ctx->writeToBuffer(m_lightBuffer, 0, m_lightsGPUData.size(), m_lightsGPUData.data());
        m_lightSlotsUploaded = m_currentActiveLightCount;
      }
    } else {
      m_lightSlotsUploaded = 0;
    }

    if (!m_lightMappingData.empty()) {
      ctx->writeToBuffer(m_lightMappingBuffer, 0, m_lightMappingData.size() * sizeof(uint16_t), m_lightMappingData.data());
    }

    if (!m_lightIdentityData.empty()) {
      ctx->writeToBuffer(m_lightIdentityBuffer, 0, m_lightIdentityData.size() * sizeof(LightIdentityGpuEntry), m_lightIdentityData.data());
    }

    // Builds, refits or keeps the light BVH from this frame's buffer indices.
    m_lightBvh.update(ctx, m_device, m_linearizedLights, m_currentActiveLightCount);

    // If there are no lights with >0 intensity, then clear the list...
    if (m_currentActiveLightCount == 0)
      clear();

    updateDebugSnapshot();

    // Generate a GPU dome light if necessary
    {
      // reset state
      m_gpuDomeLightArgs.active = false;
      m_gpuDomeLightArgs.radiance = Vector3(0.0f);
      m_gpuDomeLightArgs.textureIndex = BINDING_INDEX_INVALID;
      DomeLight activeDomeLight;
      if (getActiveDomeLight(activeDomeLight)) {
        // Ensures a texture stays in VidMem
        SceneManager& sceneManager = device()->getCommon()->getSceneManager();
        sceneManager.trackTexture(activeDomeLight.texture, m_gpuDomeLightArgs.textureIndex, true, false);

        if (m_gpuDomeLightArgs.textureIndex != BINDING_INDEX_INVALID) {
          m_gpuDomeLightArgs.active = true;
          m_gpuDomeLightArgs.radiance = activeDomeLight.radiance;
          m_gpuDomeLightArgs.worldToLightTransform = activeDomeLight.worldToLight;
        }
      }
    }

    // Reset external active light list.
    m_externalActiveDomeLight = nullptr;
    m_externalActiveLightList.clear();
  }

  static const float kNotSimilar = -1.f;
  float LightManager::isSimilar(const RtLight& a, const RtLight& b, float distanceThreshold) {
    static const float kCosAngleSimilarityThreshold = cos(5.f * kPi / 180.f);

    // Basic similarity check.
    const bool sameType = a.getType() == b.getType();

    if (!sameType)
      return kNotSimilar;

    if (a.getType() == RtLightType::Distant) {
      // Distant lights should be compared against their direction
      const float cosAngle = dot(a.getDirection(), b.getDirection());
      const bool similarDirection = cosAngle >= kCosAngleSimilarityThreshold;

      return similarDirection ? cosAngle : kNotSimilar;
    } else {
      // This is just an epsilon, at which distance should we collapse similar lights into a single light.
      const float distNormalized = length(a.getPosition() - b.getPosition()) / distanceThreshold;
      const bool similarPosition = distNormalized <= 1.f;

      if (a.getType() == RtLightType::Sphere) {
        const RtLightShaping& aShaping = a.getSphereLight().getShaping();
        const RtLightShaping& bShaping = b.getSphereLight().getShaping();
        if (aShaping.getEnabled() != bShaping.getEnabled()) {
          return kNotSimilar;
        }

        if (aShaping.getEnabled() && bShaping.getEnabled()) {
          const float cosAxis = dot(aShaping.getDirection(), bShaping.getDirection());
          if (cosAxis < kCosAngleSimilarityThreshold) {
            return kNotSimilar;
          }
          const float coneAngleDelta = std::abs(aShaping.getCosConeAngle() - bShaping.getCosConeAngle());
          if (coneAngleDelta > 0.01f) {
            return kNotSimilar;
          }
          float coneSoftnessDelta = std::abs(aShaping.getConeSoftness() - bShaping.getConeSoftness());
          if (coneSoftnessDelta > 0.01f) {
            return kNotSimilar;
          }
        }

        const RtLightGobo* pGoboA = a.getGobo();
        const RtLightGobo* pGoboB = b.getGobo();
        if ((pGoboA == nullptr) != (pGoboB == nullptr)) {
          return kNotSimilar;
        }

        if (pGoboA != nullptr && (pGoboA->texture.getUniqueKey() != pGoboB->texture.getUniqueKey() ||
                                  pGoboA->textureHash != pGoboB->textureHash)) {
          return kNotSimilar;
        }
      }

      return similarPosition ? (1.f - distNormalized) : kNotSimilar;
    }
  }

  void LightManager::shiftOrigin(const Vector3d& delta) {
    ScopedCpuProfileZone();
    const uint32_t frame = m_device->getCurrentFrameId();
    const auto move = [&](RtLight& light) {
      if (light.getFrameLastTouched() != frame) {
        light.shiftOrigin(delta);
      }
    };
    for (auto& [handle, light] : m_externalLights) {
      move(light);
    }
    for (auto& [handle, replacement] : m_externalLightReplacements) {
      for (RtLight& light : replacement.lights) {
        move(light);
      }
    }
    for (auto& [id, light] : m_externallyTrackedLights) {
      move(light);
    }

    // The game lights are keyed by their hash, which follows the position. The map nodes move as a whole, so pointers to
    // the lights stay valid. addLight matches a light that is sent again with other rounding by its distance.
    std::vector<decltype(m_lights)::node_type> nodes;
    nodes.reserve(m_lights.size());
    while (!m_lights.empty()) {
      nodes.push_back(m_lights.extract(m_lights.begin()));
    }
    for (auto& node : nodes) {
      move(node.mapped());
      XXH64_hash_t key = node.mapped().getTransformedHash();
      // Two lights that round to the same place get different keys. Only the lookup by the exact hash misses the second.
      while (m_lights.find(key) != m_lights.end()) {
        key = XXH64(&key, sizeof(key), 0);
      }
      node.key() = key;
      m_lights.insert(std::move(node));
    }
  }

  void LightManager::shiftUploadedLights(const Rc<DxvkContext>& ctx, const Vector3d& delta) {
    // m_lightsGPUData still holds what the light buffer was last filled with.
    if (m_lightBuffer == nullptr || m_lightsGPUData.empty()) {
      return;
    }
    std::vector<unsigned char> shifted(m_lightsGPUData);
    for (size_t offset = 0; offset < shifted.size(); offset += kLightGPUSize) {
      uint32_t flags;
      std::memcpy(&flags, shifted.data() + offset + kLightGPUSize - sizeof(flags), sizeof(flags));
      if ((flags >> 29) == lightTypeDistant) {
        continue;
      }
      // Every other type starts with its position.
      Vector3 position;
      std::memcpy(&position, shifted.data() + offset, sizeof(position));
      position = render_origin::shift(position, delta);
      std::memcpy(shifted.data() + offset, &position, sizeof(position));
    }
    ctx->writeToBuffer(m_lightBuffer, 0, shifted.size(), shifted.data());
    // The buffer no longer matches the CPU copy, so the next two uploads write every slot.
    std::fill(m_lightSlotChangedSerial.begin(), m_lightSlotChangedSerial.end(), m_lightPrepSerial + 1);
  }

  void LightManager::updateLight(const RtLight& in, RtLight& out) {
    // This is somewhat of a blank slate currently to allow for future improvement.
    out.isStaticCount = 0; // This light is not static anymore.
    out.setBufferIdx(in.getBufferIdx());  // We remapped this light.
    out.setStableIdentity(in.getStableIdentity());
  }

  uint32_t LightManager::allocateLightIdentity() {
    if (m_nextLightIdentity > std::numeric_limits<uint32_t>::max()) {
      throw DxvkError("Light identity space exhausted");
    }

    return static_cast<uint32_t>(m_nextLightIdentity++);
  }

  RtLight* LightManager::addLight(const RtLight& rtLight, const SceneDraw& drawCallState, const RtLightAntiCullingType antiCullingType) {
    if (drawCallState.getCategoryFlags().test(InstanceCategories::IgnoreLights))
      return nullptr;

    // Mesh->Lights Replacement
    if (antiCullingType == RtLightAntiCullingType::MeshReplacement) {
      rtLight.cacheMeshReplacementAntiCullingProperties(
        drawCallState.getTransformData().objectToWorld, drawCallState.getGeometryData().boundingBox);
    }

    return addLight(rtLight, antiCullingType);
  }

  void LightManager::addGameLight(const frontend::FixedFunctionLight::Type type, const RtLight& rtLight) {
    switch (type) {
    case frontend::FixedFunctionLight::Type::Directional:
      if (ignoreGameDirectionalLights())
        return;
      break;

    case frontend::FixedFunctionLight::Type::Point:
      if (ignoreGamePointLights())
        return;
      break;

    case frontend::FixedFunctionLight::Type::Spot:
      if (ignoreGameSpotLights())
        return;
      break;
    default:
      assert(false && "Invalid option passed to addGameLight");
      break;
    }

    if (RtxOptions::AntiCulling::isLightAntiCullingEnabled() && type == frontend::FixedFunctionLight::Type::Point) {
      // Cache the sphere light data into replacement properties so we can unify the game light and light replacement into a single case in LightManager::garbageCollection
      rtLight.cacheLightReplacementAntiCullingProperties(rtLight.getSphereLight());

      addLight(rtLight, RtLightAntiCullingType::GameLight);
    } else {
      addLight(rtLight, RtLightAntiCullingType::Ignore);
    }
  }

  RtLight* LightManager::addLight(const RtLight& rtLight, const RtLightAntiCullingType antiCullingType) {
    // This light is "off". This includes negative valued lights which in D3D games originally would act as subtractive lighting.
    const Vector3 originalRadiance = rtLight.getRadiance();
    if (originalRadiance.x < 0 || originalRadiance.y < 0 || originalRadiance.z < 0
        || (originalRadiance.x <= 0 && originalRadiance.y <= 0 && originalRadiance.z <= 0))
      return nullptr;

    RtLight* result = nullptr;
    rtLight.setLightAntiCullingType(antiCullingType);

    const auto& foundLightIt = m_lights.find(rtLight.getTransformedHash());
    if (foundLightIt != m_lights.end()) {
      // Ignore changes in the same frame
      if (foundLightIt->second.getFrameLastTouched() != m_device->getCurrentFrameId()) {
        if (!rtLight.isDynamic && !suppressLightKeeping()) {
          // Update the light - its an exact hash match (meaning it's static)
          const uint32_t isStaticCount = foundLightIt->second.isStaticCount;

          // If this light hasnt moved for N frames, put it to sleep.  This is a defeat device to stop games aggressively ramping up/down intensity as lights 
          if (isStaticCount < RtxOptions::getNumFramesToPutLightsToSleep()) {
            uint32_t bufferIdx = foundLightIt->second.getBufferIdx();
            uint32_t stableIdentity = foundLightIt->second.getStableIdentity();
            foundLightIt->second = rtLight;
            foundLightIt->second.setBufferIdx(bufferIdx);
            foundLightIt->second.setStableIdentity(stableIdentity);
          }

          // Still static, so increment our counter.
          foundLightIt->second.isStaticCount = isStaticCount + 1;
        } else {
          uint32_t bufferIdx = foundLightIt->second.getBufferIdx();
          uint32_t stableIdentity = foundLightIt->second.getStableIdentity();
          foundLightIt->second = rtLight;
          foundLightIt->second.setBufferIdx(bufferIdx);
          foundLightIt->second.setStableIdentity(stableIdentity);
        }

        // We saw this light so bump its frame counter.
        foundLightIt->second.setFrameLastTouched(m_device->getCurrentFrameId());
      }
      result = &foundLightIt->second;
    } else {
      //  Try find a similar light
      std::optional<decltype(m_lights)::iterator> similarLight;
      float bestSimilarity = kNotSimilar;
      for (auto similarLightIterator = m_lights.begin(); similarLightIterator != m_lights.end(); ++similarLightIterator) {
        const RtLight& light = similarLightIterator->second;
        if (light.getPrimInstanceOwner().getReplacementInstance() != nullptr) {
          // lights that are part of a replacement should not be considered.
          continue;
        }

        // Update the cached light if it's similar.  This should catch minor perturbations in static lights (e.g. due to precision loss)
        const float kDistanceThresholdMeters = 0.02f;
        const float kDistanceThresholdWorldUnits = kDistanceThresholdMeters * RtxOptions::getMeterToWorldUnitScale();
        const float thisLightsSimilarity = isSimilar(light, rtLight, kDistanceThresholdWorldUnits);

        if (thisLightsSimilarity >= 0.f && thisLightsSimilarity > bestSimilarity) {
          // Copy off light state.
          similarLight = similarLightIterator;
          bestSimilarity = thisLightsSimilarity;
        } 
      }

      // Add as a new light (with/out updated data depending on if a similar light was found)
      const auto& [localLightIterator, addedSuccessfully] = m_lights.try_emplace(rtLight.getTransformedHash(), rtLight);
      RtLight& localLight = localLightIterator->second;

      // Note: Ensure that the new light was added successfully (meaning that no existing light existed in the light map at the
      // given Light instance hash). This should always be the case as this code is in the "else" branch of a check to see if the
      // light exists in the map already, meaning a light with this hash should not be present in this case.
      // If this fact ever changes, use insert_or_assign instead of emplace to insert or overwrite the light in the map if that is
      // the desired behavior.
      assert(addedSuccessfully);

      if (similarLight.has_value()) {
        // Copy/interpolate any state we like from the similar light.
        updateLight(similarLight.value()->second, localLight);

        // Remove the similar light from the map
        m_lights.erase(similarLight.value());
      }

      // Record we saw this light
      localLight.setFrameLastTouched(m_device->getCurrentFrameId());
      result = &localLight;
    }
    return result;
  }

  // Creates a new externally tracked light. These lights have their lifecycle managed by external systems
  // rather than LightManager's frame-to-frame tracking and anti-culling systems.
  RtLight* LightManager::createExternallyTrackedLight(const RtLight& light) {
    auto [newLightIt, addedSuccessfully] = m_externallyTrackedLights.try_emplace(m_nextExternallyTrackedLightId, light);
    assert(addedSuccessfully);
    RtLight* newLight = &newLightIt->second;
    newLight->setExternallyTrackedLightId(m_nextExternallyTrackedLightId);
    newLight->setFrameLastTouched(m_device->getCurrentFrameId());
    m_nextExternallyTrackedLightId++;
    return newLight;
  }

  // Updates an existing externally tracked light with new data. The light's lifecycle is managed by external systems
  // rather than LightManager's frame-to-frame tracking and anti-culling systems.
  void LightManager::updateExternallyTrackedLight(RtLight* light, const RtLight& newLight) {
    assert(light->getExternallyTrackedLightId() != kInvalidExternallyTrackedLightId && " light passed to updateExternallyTrackedLight is not actually externally tracked.");

    const uint64_t externalId = light->getExternallyTrackedLightId();
    fork_hooks::updateLightStaticSleep(light, newLight, m_device, externalId);
  }

  void LightManager::addExternalLight(remixapi_LightHandle handle, const RtLight& rtlight) {
    // A light that is added again before its removal is applied stays, and keeps its temporal data.
    m_pendingExternalLightErases.erase(handle);
    m_externalDomeLights.erase(handle);

    auto found = m_externalLights.find(handle);
    if (found != m_externalLights.end()) {
      // The host's update is the light's state, so there is no static-light sleep.
      RtLight& light = found->second;
      const uint16_t bufferIdx = light.getBufferIdx();
      const uint32_t stableIdentity = light.getStableIdentity();
      light = rtlight;
      light.setBufferIdx(bufferIdx);
      light.setStableIdentity(stableIdentity);
      light.setFrameLastTouched(m_device->getCurrentFrameId());
      markExternalLightChanged(handle, &light);
      return;
    }
    // New light - copy it and set initial frame
    fork_hooks::setExternalLightEmplace(*this, handle, rtlight);
    markExternalLightChanged(handle);
  }

  void LightManager::setExternalLightKey(remixapi_LightHandle handle, AssetResolver::AssetKey key) {
    m_externalLightKeys[handle] = std::move(key);
    markExternalLightChanged(handle);
  }

  uint64_t LightManager::externalLightKey(remixapi_LightHandle handle) const {
    if (!m_externalLightKeys.empty()) {
      auto found = m_externalLightKeys.find(handle);
      if (found != m_externalLightKeys.end() && found->second.key != 0) {
        return found->second.key;
      }
    }
    return reinterpret_cast<uint64_t>(handle);
  }

  void LightManager::markExternalLightChanged(remixapi_LightHandle handle, RtLight* pLight) {
    if (pLight == nullptr) {
      auto found = m_externalLights.find(handle);
      pLight = found != m_externalLights.end() ? &found->second : nullptr;
    }
    if (pLight != nullptr) {
      pLight->setInitialHash(externalLightKey(handle));
    }
    // Turning replacements on resolves every API light, so changes are only collected while they are on.
    if (m_externalLightReplacementsEnabled) {
      m_changedExternalLights.insert(handle);
    }
  }

  void LightManager::forgetExternalLight(remixapi_LightHandle handle) {
    m_externalLightReplacements.erase(handle);
    m_externalLightKeys.erase(handle);
    m_changedExternalLights.erase(handle);
  }

  // Runs once per frame, after the queued API light changes are applied and before the lights are linearized.
  // Every API light is looked up again when the mods change (a load, a hot reload, a clash or a variant change) or
  // when replacement lights are turned on. Otherwise only the lights the host changed are looked up.
  void LightManager::resolveExternalLightReplacements() {
    const std::unique_ptr<AssetReplacer>& replacer = device()->getCommon()->getSceneManager().getAssetReplacer();
    const bool enabled = replacer != nullptr && RtxOptions::getEnableReplacementLights() && replacer->hasAnyMods();
    if (!enabled) {
      m_externalLightReplacementsEnabled = false;
      m_externalLightReplacements.clear();
      m_changedExternalLights.clear();
      return;
    }
    const uint64_t epoch = replacer->getExternalAssetGlobalEpoch();
    const bool resolveAll = !m_externalLightReplacementsEnabled || epoch != m_externalLightReplacementEpoch;
    m_externalLightReplacementsEnabled = true;
    m_externalLightReplacementEpoch = epoch;
    if (resolveAll) {
      for (const auto& [handle, light] : m_externalLights) {
        resolveExternalLightReplacement(*replacer, handle, light);
      }
    } else {
      for (const remixapi_LightHandle handle : m_changedExternalLights) {
        auto found = m_externalLights.find(handle);
        if (found != m_externalLights.end()) {
          resolveExternalLightReplacement(*replacer, handle, found->second);
        }
      }
    }
    m_changedExternalLights.clear();
  }

  // Looks the light up by the host's asset key, then by each of its aliases, then by the light handle (the hash the
  // host created the light with), and builds the lights that render in its place.
  void LightManager::resolveExternalLightReplacement(AssetReplacer& replacer, remixapi_LightHandle handle, const RtLight& source) {
    const uint64_t handleKey = reinterpret_cast<uint64_t>(handle);
    uint64_t matchedKey = 0;
    const auto lookup = [&replacer, &matchedKey](uint64_t key) {
      std::shared_ptr<const ReplacementBucket> bucket = replacer.getReplacementsForLight(key);
      if (bucket != nullptr) {
        matchedKey = key;
      }
      return bucket;
    };
    const AssetResolver::AssetKey* key = nullptr;
    if (!m_externalLightKeys.empty()) {
      auto found = m_externalLightKeys.find(handle);
      if (found != m_externalLightKeys.end()) {
        key = &found->second;
      }
    }
    const std::shared_ptr<const ReplacementBucket> bucket = AssetResolver::resolve(key, handleKey, lookup);
    if (bucket == nullptr) {
      m_externalLightReplacements.erase(handle);
      return;
    }

    ExternalLightReplacement& entry = m_externalLightReplacements[handle];
    entry.bucket = bucket;
    const Matrix4 transform = LightUtils::getLightTransform(source);
    size_t slot = 0;
    for (const AssetReplacement& replacement : bucket->replacements) {
      if (replacement.type != AssetReplacement::eLight || !replacement.lightData.has_value()) {
        continue;  // Meshes under lights are not supported.
      }
      LightData replacementLight = replacement.lightData.value();
      // Merged before the transform, since a replacement can take its type, position and shape from the API light.
      replacementLight.merge(source);
      RtLight light = replacementLight.toRtLight();
      if (replacementLight.relativeTransform()) {
        light.applyTransform(transform);
      }
      light.isDynamic = source.isDynamic;
      light.ignoreViewModel = source.ignoreViewModel;
      light.indirectRadianceScale = source.indirectRadianceScale;
      light.setInitialHash(matchedKey);
      light.setFrameLastTouched(source.getFrameLastTouched());
      if (slot < entry.lights.size()) {
        // A light in the same slot keeps its buffer index and identity, so temporal reuse follows it.
        RtLight& kept = entry.lights[slot];
        const uint16_t bufferIdx = kept.getBufferIdx();
        const uint32_t stableIdentity = kept.getStableIdentity();
        kept = light;
        kept.setBufferIdx(bufferIdx);
        kept.setStableIdentity(stableIdentity);
      } else {
        entry.lights.push_back(light);
      }
      ++slot;
    }
    entry.lights.erase(entry.lights.begin() + slot, entry.lights.end());

    if (m_loggedExternalLightReplacements.insert(handle).second) {
      Logger::info(str::format("[LightReplacement] API light ", hashToString(handleKey), " matched light_",
                               hashToString(matchedKey), " with ", slot, slot == 1 ? " light." : " lights."));
    }
  }

  void LightManager::removeExternalLight(remixapi_LightHandle handle) {
    fork_hooks::disableExternalLightQueue(*this, handle);
    m_externalLightKeys.erase(handle);
    m_externalDomeLights.erase(handle);
  }

  bool LightManager::getActiveDomeLight(DomeLight& domeLightOut) {
    if (m_externalActiveDomeLight == nullptr) {
      return false;
    }

    if (m_externalDomeLights.size() == 0) {
      m_externalActiveDomeLight = nullptr;
      return false;
    }

    auto found = m_externalDomeLights.find(m_externalActiveDomeLight);
    if (found == m_externalDomeLights.end()) {
      // Invalid active dome light, reset it
      m_externalActiveDomeLight = nullptr;
      return false;
    }

    domeLightOut = found->second;

    return true;
  }

  const DomeLightArgs& LightManager::getDomeLightArgs() {
    const remixapi_LightHandle activeDomeLightHandle = m_externalActiveDomeLight;
    DomeLight activeDomeLight;
    if (!getActiveDomeLight(activeDomeLight) && activeDomeLightHandle != nullptr) {
      m_gpuDomeLightArgs.active = false;
      m_gpuDomeLightArgs.radiance = Vector3(0.0f);
      m_gpuDomeLightArgs.textureIndex = BINDING_INDEX_INVALID;
    }

    return m_gpuDomeLightArgs;
  }

  void LightManager::trackGoboTextures() {
    // Note: Queued API light changes are applied first. A light that changes after its index is assigned would render
    // without its gobo for that frame.
    fork_hooks::flushPendingLightMutations(*this);

    if (!enableGobos()) {
      return;
    }

    SceneManager& sceneManager = device()->getCommon()->getSceneManager();
    const RtxTextureManager& textureManager = device()->getCommon()->getTextureManager();

    // Note: Every gobo index is resolved again each frame, so no light keeps an index from an earlier texture table.
    // A light that is updated after this call has no index and renders without its gobo for that frame.
    const auto trackGoboTexture = [&sceneManager, &textureManager](const RtLight& light) {
      const RtLightGobo* pGobo = light.getGobo();
      if (pGobo == nullptr) {
        return;
      }

      TextureRef texture = pGobo->texture;
      if (!texture.isValid() && pGobo->textureHash != 0) {
        TextureRef keyed;
        if (textureManager.findTextureByUniqueKey(pGobo->textureHash, keyed) && keyed.getImageHash() == pGobo->textureHash) {
          texture = keyed;
        }
      }

      // Note: Tracked synchronously like the dome light texture so all of its mips stay resident.
      uint32_t textureIndex = BINDING_INDEX_INVALID;
      sceneManager.trackTexture(texture, textureIndex, true, false);

      // Note: A texture without an image would sample the black dummy texture and turn the light off,
      // so the light renders without its gobo until the texture has an image.
      const DxvkImageView* pImageView = texture.getImageView();
      if (textureIndex >= BINDING_INDEX_INVALID || pImageView == nullptr) {
        const Rc<ManagedTexture>& managedTexture = texture.getManagedTexture();
        if (managedTexture != nullptr && managedTexture->m_state.load() == ManagedTexture::State::kFailed) {
          ONCE(Logger::warn("A light gobo texture failed to load. Lights using it are rendered without their gobo."));
        }

        light.setGoboTexture(BINDING_INDEX_INVALID, 1, 1, VK_FORMAT_UNDEFINED);
        return;
      }

      // Note: The automatic aspect uses the asset's size, as smaller mips round the sides of the image.
      const Rc<ManagedTexture>& managedTexture = texture.getManagedTexture();
      const bool hasAssetData = managedTexture != nullptr && managedTexture->m_assetData != nullptr;
      const VkExtent3D extent = hasAssetData ? managedTexture->m_assetData->info().extent : pImageView->mipLevelExtent(0);
      light.setGoboTexture(static_cast<uint16_t>(textureIndex), extent.width, extent.height, pImageView->info().format);
    };

    for (auto&& pair : m_lights) {
      trackGoboTexture(pair.second);
    }

    for (auto&& pair : m_externallyTrackedLights) {
      trackGoboTexture(pair.second);
    }

    for (auto&& pair : m_externalLights) {
      trackGoboTexture(pair.second);
    }

    // A replaced API light renders from its replacement lights, so their gobos need indices too.
    for (auto&& pair : m_externalLightReplacements) {
      for (const RtLight& light : pair.second.lights) {
        trackGoboTexture(light);
      }
    }

    // Note: An image without flipbook cells wraps or clamps in its sampler, so anisotropic taps past its edge follow its wrap mode.
    Resources& resources = device()->getCommon()->getResources();
    const auto trackGoboSampler = [&](const VkSamplerAddressMode addressMode) {
      return sceneManager.trackSampler(resources.getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, addressMode, 0.0f, true));
    };

    m_goboSamplerIndices[lightGoboWrapClamp] = trackGoboSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    m_goboSamplerIndices[lightGoboWrapRepeat] = trackGoboSampler(VK_SAMPLER_ADDRESS_MODE_REPEAT);
    m_goboSamplerIndices[lightGoboWrapMirror] = trackGoboSampler(VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT);
    m_goboSamplerIndices[lightGoboWrapExtend] = m_goboSamplerIndices[lightGoboWrapClamp];
  }

  void LightManager::addExternalDomeLight(remixapi_LightHandle handle, const DomeLight& domeLight) {
    // The dome light takes the place of an analytical light with the same handle.
    if (m_externalLights.count(handle) != 0) {
      fork_hooks::disableExternalLightQueue(*this, handle);
    }

    auto found = m_externalDomeLights.find(handle);
    if (found != m_externalDomeLights.end()) {
      // TODO: warn the user about id collision,
      //       or just overwriting existing one is fine?
      found->second = domeLight;
    } else {
      m_externalDomeLights.emplace(handle, domeLight);
    }
  }

  void LightManager::addExternalLightInstance(remixapi_LightHandle enabledLight) {
    // Queue activation to be applied at frame start
    m_pendingExternalActiveLights.insert(enabledLight);
  }

  void LightManager::registerPersistentExternalLight(remixapi_LightHandle handle) {
    fork_hooks::registerPersistentLight(*this, handle);
  }

  void LightManager::unregisterPersistentExternalLight(remixapi_LightHandle handle) {
    fork_hooks::unregisterPersistentLight(*this, handle);
  }

  void LightManager::queueAutoInstancePersistent() {
    fork_hooks::queueAutoInstancePersistent(*this);
  }

  void LightManager::setRaytraceArgs(RaytraceArgs& raytraceArgs, uint32_t rtxdiInitialLightSamples, uint32_t volumeRISInitialLightSamples, uint32_t risLightSamples) const
  {
    // The algorithm below performs two tasks:
    // 1. Fills raytraceArgs.lightRanges[] with light range offsets and counts;
    // 2. Distributes the RTXDI and RIS samples statically among the light types, proportional to the light counts.
    //
    // The distribution code makes sure that there is at least one sample for each non-empty type, and the rest is
    // approximate, i.e. the sample counts set by the user are just guidelines and the actual total count can be
    // slightly different.

    raytraceArgs.lightGoboArgs.samplerIndices.x = m_goboSamplerIndices[lightGoboWrapClamp];
    raytraceArgs.lightGoboArgs.samplerIndices.y = m_goboSamplerIndices[lightGoboWrapRepeat];
    raytraceArgs.lightGoboArgs.samplerIndices.z = m_goboSamplerIndices[lightGoboWrapMirror];
    raytraceArgs.lightGoboArgs.samplerIndices.w = m_goboSamplerIndices[lightGoboWrapExtend];
    raytraceArgs.lightGoboArgs.enablePreviousLightGobos =
      enableGobos() && m_previousLightBufferTextureGeneration == m_lightBufferTextureGeneration;

    uint32_t animatedLightIndices[lightGoboAnimatedLightCapacity] = {};
    for (size_t i = 0; i < m_animatedGoboLights.size(); ++i) {
      animatedLightIndices[i] = m_animatedGoboLights[i].second;
    }

    static_assert(sizeof(animatedLightIndices) == sizeof(raytraceArgs.lightGoboArgs.animatedLightIndices));
    std::memcpy(raytraceArgs.lightGoboArgs.animatedLightIndices, animatedLightIndices, sizeof(animatedLightIndices));
    raytraceArgs.lightGoboArgs.animatedLightCount = static_cast<uint32_t>(m_animatedGoboLights.size());

    raytraceArgs.rtxdiTotalSampleCount = 0;
    raytraceArgs.volumeRISTotalSampleCount = 0;
    raytraceArgs.risTotalSampleCount = 0;

    // Calculate the requested amount of samples per active light, but no more than 1
    const float rtxdiSamplesPerLight = std::min(1.f, (float)rtxdiInitialLightSamples / std::max(m_currentActiveLightCount, 1u));
    const float volumeRISSamplesPerLight = std::min(1.f, (float)volumeRISInitialLightSamples / std::max(m_currentActiveLightCount, 1u));
    const float risSamplesPerLight = std::min(1.f, (float)risLightSamples / std::max(m_currentActiveLightCount, 1u));

    // Go over all light types and ranges
    for (uint32_t lightType = 0; lightType < lightTypeCount; ++lightType) {
      const LightRange& srcRange = m_lightTypeRanges[lightType];
      LightRangeInfo& dstRange = raytraceArgs.lightRanges[lightType];

      // Copy the range info
      dstRange.offset = srcRange.offset;
      dstRange.count = srcRange.count;

      // Calculate the actual sample counts for this light type
      // Note: uint16 safe to use here as the total number of samples to take is a uint16 to begin with and thus these values
      // for per-light type sample counts should not be greater.
      dstRange.rtxdiSampleCount = (srcRange.count > 0 && rtxdiSamplesPerLight > 0.f)
        ? std::max((uint16_t)1u, (uint16_t) roundf(rtxdiSamplesPerLight * (float) srcRange.count)) : 0u;
      dstRange.volumeRISSampleCount = (srcRange.count > 0 && volumeRISSamplesPerLight > 0.f)
        ? std::max((uint16_t)1u, (uint16_t) roundf(volumeRISSamplesPerLight * (float) srcRange.count)) : 0u;
      dstRange.risSampleCount = (srcRange.count > 0 && risSamplesPerLight > 0.f)
        ? std::max((uint16_t)1u, (uint16_t) roundf(risSamplesPerLight * (float) srcRange.count)) : 0u;

      // Count the total samples - necessary to compute the correct PDF during sampling (not currently used by RTXDI anymore
      // at least due to changing how it does its sampling, still in use in other cases though).
      raytraceArgs.rtxdiTotalSampleCount += dstRange.rtxdiSampleCount;
      raytraceArgs.volumeRISTotalSampleCount += dstRange.volumeRISSampleCount;
      raytraceArgs.risTotalSampleCount += dstRange.risSampleCount;
    }

    m_lightBvh.setRaytraceArgs(raytraceArgs);
  }

  uint LightManager::getLightCount(uint type) {
    if (type >= lightTypeCount) {
      return 0;
    }
    return m_lightTypeRanges[type].count;
  }

}  // namespace dxvk
