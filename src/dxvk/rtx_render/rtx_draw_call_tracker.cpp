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
#include <ppl.h>
#include <intrin.h>
#include "rtx_draw_call_tracker.h"
#include "translator/rtx_translator_lifetime.h"
#include "rtx_options.h"
#include "rtx_ray_portal_manager.h"
#include "rtx_render_origin.h"
#include "rtx_intersection_test.h"
#include "dxvk_device.h"
#include "dxvk_perf_counters.h"
#include "../util/util_struct_hash.h"


namespace dxvk {

  // Compute which lookup-key fields differ from the RI's cached values and write
  // the lookup-drift bits to ri->dirtyFlags (dynamic-feature bits are preserved).
  // Caller is expected to invoke this BEFORE overwriting the RI's cached fields.
  static void computeDirtyFlags(
      ReplacementInstance* ri, const ReplacementInstance::LookupKey& key) {
    ri->dirtyFlags.clr(ReplacementInstance::kLookupDriftMask);
    // This function is only called when the full identity hash doesn't match, so something must have changed.
    if (std::memcmp(&ri->objectToWorld, &key.transform, sizeof(Matrix4)) != 0) {
      ri->dirtyFlags.set(ReplacementInstance::DirtyFlag::Transform);
    }
    if (ri->vertexPositionHash != key.vertexPositionHash) {
      ri->dirtyFlags.set(ReplacementInstance::DirtyFlag::VertexPosHash);
    }
    if (ri->materialHash != key.materialHash) {
      ri->dirtyFlags.set(ReplacementInstance::DirtyFlag::MaterialHash);
    }
    // textureTransform/texgenMode aren't fed into a dedicated dirty bit yet —
    // surface state on the preserve path is reused as-is, so any drift here (terrain
    // baker rewriting view→cascade space, free-camera view-space texgen) needs to
    // force the dynamic path until the preserve path can refresh those fields. Bundle
    // into the catch-all Other bit so usePreservePath's isClear() check fails.
    if (std::memcmp(&ri->textureTransform, &key.textureTransform, sizeof(Matrix4)) != 0 ||
        ri->texgenMode != key.texgenMode) {
      ri->dirtyFlags.set(ReplacementInstance::DirtyFlag::Other);
    }
    if ((ri->dirtyFlags & ReplacementInstance::kLookupDriftMask).isClear()) {
      ri->dirtyFlags.set(ReplacementInstance::DirtyFlag::Other);
    }
  }

  DrawCallTracker::DrawCallTracker(DxvkDevice* device)
    : m_device(device) {
  }

  uint32_t DrawCallTracker::frameId() const {
    return m_device->getCurrentFrameId();
  }

  XXH64_hash_t DrawCallTracker::computeIdentityHash(
      const SceneDraw& drawCallState,
      const MaterialData* overrideMaterialData) {
    struct IdentityHashData{
      XXH64_hash_t geoHash;
      XXH64_hash_t matHash;
      XXH64_hash_t boneHash;
      XXH64_hash_t overrideMaterialHash;
      Matrix4 xform;
      Matrix4 textureTransform;
      uint32_t categories;
      // Packed: cameraType (bits 0-7), texgenMode (bits 8-15), isUsingRaytracedRenderTarget (bit 16),
      // secondaryRaysOnly (bit 17).
      uint32_t miscFlags;
    };

    // {} value-initializes the entire object.
    IdentityHashData data{};

    data.geoHash = drawCallState.getGeometryData().getHashForRule(rules::FullGeometryHash);
    data.matHash = drawCallState.getMaterialData().getHash();
    data.overrideMaterialHash = overrideMaterialData != nullptr
        ? overrideMaterialData->getHash()
        : kEmptyHash;
    data.xform = drawCallState.getTransformData().objectToWorld;
    data.categories = drawCallState.getCategoryFlags().raw();
    data.boneHash = drawCallState.getSkinningState().boneHash;
    data.textureTransform = drawCallState.getTransformData().textureTransform;

    // Note: these could be packed tighter, if we have more small values that need to be included.
    static_assert(CameraType::Count <= (1u << 8), "CameraType no longer fits in the 8 bits allocated to it in IdentityHashData::miscFlags");
    static_assert(static_cast<uint32_t>(TexGenMode::Count) <= (1u << 8), "TexGenMode no longer fits in the 8 bits allocated to it in IdentityHashData::miscFlags");
    data.miscFlags = static_cast<uint32_t>(drawCallState.cameraType)
        | (static_cast<uint32_t>(drawCallState.getTransformData().texgenMode) << 8)
        | (drawCallState.isUsingRaytracedRenderTarget ? (1u << 16) : 0u)
        | (drawCallState.secondaryRaysOnly ? (1u << 17) : 0u);

    return hashStructByMemory<IdentityHashData,
        &IdentityHashData::geoHash,
        &IdentityHashData::matHash,
        &IdentityHashData::boneHash,
        &IdentityHashData::overrideMaterialHash,
        &IdentityHashData::xform,
        &IdentityHashData::textureTransform,
        &IdentityHashData::categories,
        &IdentityHashData::miscFlags>(data);
  }

  void DrawCallTracker::eraseFromSpatialMap(
      std::unordered_map<XXH64_hash_t, ReplacementSpatialMap>& mapOfMaps,
      XXH64_hash_t bucketKey,
      XXH64_hash_t transformHash,
      const ReplacementInstance* data) {
    auto iter = mapOfMaps.find(bucketKey);
    if (iter != mapOfMaps.end()) {
      iter->second.erase(transformHash, data);
      if (iter->second.size() == 0) {
        mapOfMaps.erase(iter);
      }
    }
  }

  ReplacementInstance* DrawCallTracker::reassociateMatch(
      ReplacementInstance* match,
      const ReplacementInstance::LookupKey& key,
      ReplacementSpatialMap* moveInAssetMap) {
    noteRekeyOrDestroy(match);
    m_identityHashMap.erase(match->identityHash);
    match->identityHash = key.identityHash;
    match->vertexPositionHash = key.vertexPositionHash;
    match->materialHash = key.materialHash;
    match->centroid = key.worldPos;

    if (moveInAssetMap) {
      match->spatialCacheTransformHash = moveInAssetMap->move(
          match->spatialCacheTransformHash, key.worldPos, key.transform, match);
    }

    m_identityHashMap[key.identityHash] = match;
    return match;
  }

  void DrawCallTracker::removeReplacementInstancesWithSpatialMapHash(XXH64_hash_t spatialMapKey) {
    for (size_t i = 0; i < m_replacementInstances.size();) {
      ReplacementInstance* replacementInstance = m_replacementInstances[i].get();
      if (replacementInstance->spatialMapHash == spatialMapKey) {
        destroyReplacementInstance(replacementInstance);
        std::swap(m_replacementInstances[i], m_replacementInstances.back());
        m_replacementInstances.pop_back();
        continue;
      }
      ++i;
    }
  }

  ReplacementInstance* DrawCallTracker::findOrCreateReplacementInstance(
      const ReplacementInstance::LookupKey& key) {
    ScopedCpuProfileZone();
    const uint32_t currentFrameId = frameId();

    // Level 1: exact identity match.
    // Draw calls with the same identity hash (same geometry, material, transform) return
    // the same ReplacementInstance even if already seen this frame. This handles two-pass rendering where
    // the game draws the same mesh twice (e.g., base pass + overlay). The second pass
    // merges into the same instance via mergeInstanceHeuristics in updateInstance.
    auto exactMatchIter = m_identityHashMap.find(key.identityHash);
    if (exactMatchIter != m_identityHashMap.end()) {
      // identityHash includes transform/material/vertex hashes, so all key fields
      // match this RI's cached values by construction. Nothing changed since last
      // submission of this identity.
      //
      // Only clear lookup-drift bits on the first lookup of a new frame. A second lookup
      // within the same frame (two-pass rendering) must not clobber flags the L2
      // path set when first matching this RI for the current frame. Dynamic-feature
      // bits persist until the dynamic path runs.
      ReplacementInstance* match = exactMatchIter->second;
      if (match->frameLastSeen != currentFrameId) {
        match->dirtyFlags.clr(ReplacementInstance::kLookupDriftMask);
      }
      perf::countD3D9(perf::D3D9Ctr::TrackerExact);
      return match;
    }

    // Level 2: tracking hash (topological, stable for animated geometry) + spatial proximity
    const float uniqueObjectDistanceSqr = RtxOptions::getUniqueObjectDistanceSqr();
    const float spatialMapCellSize = RtxOptions::uniqueObjectDistance() * 2.f;

    auto l2Filter = [&](const ReplacementInstance* candidate) {
      return candidate->frameLastSeen != currentFrameId &&
             candidate->materialHash == key.materialHash;
    };

    auto spatialMapIter = m_assetSpatialMaps.find(key.spatialMapHash);
    if (spatialMapIter != m_assetSpatialMaps.end()) {
      // Try exact transform + vertex position hash match first
      ReplacementInstance* exactTransformMatch = nullptr;
      spatialMapIter->second.forEachAtTransform(key.transform, [&](const ReplacementInstance* candidate) {
        if (candidate->vertexPositionHash == key.vertexPositionHash && l2Filter(candidate)) {
          exactTransformMatch = const_cast<ReplacementInstance*>(candidate);
          return true;
        }
        return false;
      });
      if (exactTransformMatch != nullptr) {
        // Compute diff before reassociation. Transform/vertex/spatialMap match
        // by construction here; only material can diverge (l2Filter requires
        // material match, so usually nothing differs at this point).
        computeDirtyFlags(exactTransformMatch, key);
        noteRekeyOrDestroy(exactTransformMatch);
        m_identityHashMap.erase(exactTransformMatch->identityHash);
        exactTransformMatch->identityHash = key.identityHash;
        m_identityHashMap[key.identityHash] = exactTransformMatch;
        perf::countD3D9(perf::D3D9Ctr::TrackerTransform);
        return exactTransformMatch;
      }

      // Spatial nearest-neighbor search
      float nearestDistSqr = FLT_MAX;
      const ReplacementInstance* nearestMatch = spatialMapIter->second.getNearestData(
        key.worldPos, uniqueObjectDistanceSqr, nearestDistSqr, l2Filter);

      if (nearestMatch != nullptr) {
        // Compute diff before reassociation overwrites the cached fields. The
        // transform differs (otherwise we would have hit the exact-transform
        // branch above); other fields may also have changed.
        ReplacementInstance* match = const_cast<ReplacementInstance*>(nearestMatch);
        computeDirtyFlags(match, key);
        perf::countD3D9(perf::D3D9Ctr::TrackerSpatial);
        return reassociateMatch(match, key, &spatialMapIter->second);
      }

    }

    // Level 3: no match — create a new ReplacementInstance.
    auto newReplacementInstance = std::make_unique<ReplacementInstance>(
        key, m_nextReplacementInstanceId++, currentFrameId);
    ReplacementInstance* replacementInstance = newReplacementInstance.get();

    m_identityHashMap[key.identityHash] = replacementInstance;

    auto [mapIter, inserted] = m_assetSpatialMaps.try_emplace(key.spatialMapHash, spatialMapCellSize);
    replacementInstance->spatialCacheTransformHash =
        mapIter->second.insert(key.worldPos, key.transform, replacementInstance);

    m_replacementInstances.push_back(std::move(newReplacementInstance));

    perf::countD3D9(perf::D3D9Ctr::TrackerNew);
    return replacementInstance;
  }

  ReplacementInstance* DrawCallTracker::findOrCreateReplacementInstance(
      const SceneDraw& drawCallState,
      const RayPortalManager& rayPortalManager,
      const MaterialData* overrideMaterialData) {
    // Tracking hash uses topology only (indices + geometry descriptor), matching how the
    // baseline grouped instances by BlasEntry (topological hash). The material hash is used
    // as a filter in the spatial search, not as part of the key — this allows matching
    // even when the material changes between frames (LOD, texture animation).
    const auto& hashes = drawCallState.getGeometryData().hashes;
    const Matrix4& objectToWorld = drawCallState.getTransformData().objectToWorld;
    const XXH64_hash_t topologyHash = hashes.getHashForRule<rules::TopologicalHash>();

    const ReplacementInstance::LookupKey key {
      computeIdentityHash(drawCallState, overrideMaterialData),
      topologyHash,
      drawCallState.getMaterialData().getHash(),
      hashes[HashComponents::VertexPosition],
      drawCallState.getGeometryData().boundingBox.getTransformedCentroid(objectToWorld),
      objectToWorld,
      drawCallState.getTransformData().textureTransform,
      drawCallState.getTransformData().texgenMode
    };

    ReplacementInstance* result = findOrCreateReplacementInstance(key);

    // Portal-aware matching for ViewModel draw calls: if the normal lookup created a
    // brand-new ReplacementInstance (no existing prims), try matching through portals.
    if (result->prims.empty() &&
        drawCallState.cameraType == CameraType::ViewModel &&
        RtxOptions::useRayPortalVirtualInstanceMatching()) {
      ReplacementInstance* portalResult = tryPortalMatch(result, key, rayPortalManager);
      if (portalResult != nullptr) {
        perf::countD3D9(perf::D3D9Ctr::TrackerPortal);
        return portalResult;
      }
    }

    return result;
  }

  ReplacementInstance* DrawCallTracker::findReplacementInstanceByIdentity(XXH64_hash_t identityHash) {
    auto it = m_identityHashMap.find(identityHash);
    return (it != m_identityHashMap.end()) ? it->second : nullptr;
  }

  ReplacementInstance* DrawCallTracker::tryPortalMatch(
      ReplacementInstance* newInstance,
      const ReplacementInstance::LookupKey& key,
      const RayPortalManager& rayPortalManager) {
    const uint32_t currentFrameId = frameId();
    const float uniqueObjectDistanceSqr = RtxOptions::getUniqueObjectDistanceSqr();

    auto spatialMapIter = m_assetSpatialMaps.find(key.spatialMapHash);
    if (spatialMapIter == m_assetSpatialMaps.end()) {
      return nullptr;
    }

    auto portalFilter = [&](const ReplacementInstance* candidate) {
      return candidate != newInstance &&
             candidate->frameLastSeen != currentFrameId &&
             candidate->materialHash == key.materialHash;
    };

    for (auto& rayPortalPair : rayPortalManager.getRayPortalPairInfos()) {
      if (!rayPortalPair.has_value()) {
        continue;
      }
      for (uint32_t portalIdx = 0; portalIdx < 2; portalIdx++) {
        const auto& rayPortal = rayPortalPair->pairInfos[portalIdx];
        const Vector3 virtualPos = rayPortalManager.getVirtualPosition(
            key.worldPos, rayPortal.portalToOpposingPortalDirection);

        float nearestDistSqr = FLT_MAX;
        const ReplacementInstance* portalMatch = spatialMapIter->second.getNearestData(
            virtualPos, uniqueObjectDistanceSqr, nearestDistSqr, portalFilter);

        if (portalMatch != nullptr) {
          destroyReplacementInstance(newInstance);
          // When this code was written, newInstance would always be the last element
          // of m_replacementInstances. If this assert fires, that assumption is no
          // longer true. Either restore that assumption, or change this code to search
          // for the correct ReplacementInstance to remove.
          assert(m_replacementInstances.back().get() == newInstance &&
                 "tryPortalMatch: newInstance must be the last element");
          m_replacementInstances.pop_back();

          ReplacementInstance* match = const_cast<ReplacementInstance*>(portalMatch);
          computeDirtyFlags(match, key);
          return reassociateMatch( match, key, &spatialMapIter->second);
        }
      }
    }

    return nullptr;
  }

  void DrawCallTracker::destroyReplacementInstance(ReplacementInstance* replacementInstance) {
    if (!replacementInstance) {
      return;
    }

    noteRekeyOrDestroy(replacementInstance);
    m_identityHashMap.erase(replacementInstance->identityHash);

    eraseFromSpatialMap(m_assetSpatialMaps, replacementInstance->spatialMapHash,
        replacementInstance->spatialCacheTransformHash, replacementInstance);

    replacementInstance->clear();
  }

  void DrawCallTracker::garbageCollectReplacementInstances(
      RtCamera& camera,
      bool isAntiCullingSupported,
      bool parallelScan,
      uint32_t keptCutFrame) {
    translator::LifetimeFrame lifetime = translator::LifetimeFrame::read(camera, isAntiCullingSupported, false);
    lifetime.keptCutFrame = keptCutFrame;
    collectReplacementInstances(lifetime, parallelScan);
  }

  namespace {
    // Geometry that is new every frame is drawn under a new instance every frame, so its last instance is stale as soon
    // as a frame does not draw it.
    bool isStaleReplacementInstance(const ReplacementInstance& ri, const translator::LifetimeFrame& lifetime) {
      return ri.frameLastSeen + (ri.newGeometryEveryFrame ? 1u : lifetime.framesToKeepObjects) <= lifetime.currentFrame;
    }
  }

  bool DrawCallTracker::keepReplacementInstance(const ReplacementInstance& replacementInstance,
                                                const translator::LifetimeFrame& lifetime) {
    if (!isStaleReplacementInstance(replacementInstance, lifetime)) {
      return true;
    }
    if (replacementInstance.newGeometryEveryFrame || replacementInstance.hostInstancedReplacement) {
      return false;
    }

    // translator::LifetimePolicy (shared with the scene's transient lane).
    translator::UnseenObject unseen;
    unseen.frameLastSeen = replacementInstance.frameLastSeen;
    unseen.frameCreated = replacementInstance.frameCreated;
    unseen.categories = replacementInstance.categoryFlags;
    unseen.skinned = replacementInstance.isSkinned;
    unseen.wasMovingWhenLastSeen = replacementInstance.dirtyFlags.test(ReplacementInstance::DirtyFlag::Transform);
    unseen.geometryBounds = &replacementInstance.geometryBoundingBox;
    unseen.lightBounds = &replacementInstance.lightBoundingBox;
    unseen.objectToWorld = &replacementInstance.objectToWorld;
    return translator::LifetimePolicy::keepUnseen(unseen, lifetime);
  }

  void DrawCallTracker::collectReplacementInstances(const translator::LifetimeFrame& lifetimeIn, bool parallelScan) {
    const uint32_t currentFrame = frameId();
    const bool forceGC = (m_replacementInstances.size() >=
        RtxOptions::AntiCulling::Object::numObjectsToKeep());
    translator::LifetimeFrame lifetime = lifetimeIn;
    lifetime.currentFrame = currentFrame;
    lifetime.forceCollect = forceGC;
    const auto isStale = [&](const ReplacementInstance& ri) {
      return isStaleReplacementInstance(ri, lifetime);
    };

    // rtx.parallelScenePrepScans: the stale replacement instances are found on worker threads, and the
    // loop below then only reads their flags. The flags move with the instances when the loop swap-removes one.
    std::vector<uint8_t>& stale = m_gcStaleScratch;
    const bool useStaleFlags = parallelScan && m_replacementInstances.size() >= 4096;
    if (useStaleFlags) {
      const uint32_t count = uint32_t(m_replacementInstances.size());
      stale.resize(count);
      constexpr uint32_t kChunk = 1024;
      concurrency::parallel_for<uint32_t>(0, (count + kChunk - 1) / kChunk, [&](uint32_t chunk) {
        const uint32_t end = std::min(count, (chunk + 1) * kChunk);
        for (uint32_t i = chunk * kChunk; i < end; ++i) {
          if (i + 8 < end) {
            _mm_prefetch(reinterpret_cast<const char*>(&m_replacementInstances[i + 8]->frameLastSeen), _MM_HINT_T0);
          }
          const ReplacementInstance& ri = *m_replacementInstances[i];
          stale[i] = isStale(ri) ? 1 : 0;
        }
      });
    }

    for (size_t i = 0; i < m_replacementInstances.size();) {
      if (useStaleFlags && stale[i] == 0) {
        ++i;
        continue;
      }
      ReplacementInstance* replacementInstance = m_replacementInstances[i].get();

      if (!keepReplacementInstance(*replacementInstance, lifetime)) {
        destroyReplacementInstance(replacementInstance);
        std::swap(m_replacementInstances[i], m_replacementInstances.back());
        m_replacementInstances.pop_back();
        if (useStaleFlags) {
          stale[i] = stale.back();
          stale.pop_back();
        }
        continue;
      }
      ++i;
    }
  }

  void DrawCallTracker::clear() {
    ++m_retainedSteadyEpoch;
    ++m_retainedSteadyClearEpoch;
    m_retainedSteadyInvalidations.clear();
    m_identityHashMap.clear();
    m_assetSpatialMaps.clear();
    m_replacementInstances.clear();
  }

  void DrawCallTracker::shiftOrigin(const Vector3d& delta) {
    const uint32_t currentFrameId = frameId();
    for (const auto& owned : m_replacementInstances) {
      ReplacementInstance* replacementInstance = owned.get();
      if (replacementInstance->frameLastSeen == currentFrameId) {
        continue;
      }
      replacementInstance->shiftOrigin(delta);
      const auto spatialMap = m_assetSpatialMaps.find(replacementInstance->spatialMapHash);
      if (spatialMap != m_assetSpatialMaps.end()) {
        replacementInstance->spatialCacheTransformHash = spatialMap->second.move(
            replacementInstance->spatialCacheTransformHash, replacementInstance->centroid,
            replacementInstance->objectToWorld, replacementInstance);
      }
      if (!replacementInstance->identityHashHasTransform) {
        continue;
      }
      // The identity hash holds the transform before the shift. An equal object that now stands where this one stood
      // would find this instance by it, so the instance gets a hash no draw has. The spatial search then finds it.
      noteRekeyOrDestroy(replacementInstance);
      const auto identity = m_identityHashMap.find(replacementInstance->identityHash);
      if (identity != m_identityHashMap.end() && identity->second == replacementInstance) {
        m_identityHashMap.erase(identity);
      }
      replacementInstance->identityHash = XXH3_64bits_withSeed(&replacementInstance->identityHash, sizeof(XXH64_hash_t),
                                                               replacementInstance->id);
      m_identityHashMap[replacementInstance->identityHash] = replacementInstance;
    }
  }

  void DrawCallTracker::rebuildSpatialMaps(float cellSize) {
    for (auto& [hash, spatialMap] : m_assetSpatialMaps) {
      spatialMap.rebuild(cellSize);
    }
  }

}  // namespace dxvk
