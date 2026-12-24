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
#pragma once

#include <algorithm>
#include <cstdint>

// Rules that decide how much of a scene's alpha-tested geometry gets an opacity micromap, kept free of Vulkan and
// instance types so they can be unit tested (tests/rtx/unit/test_omm_coverage_rules.cpp).
namespace OmmCoverageRules {

  // ---- Subdivision level of a mesh ----

  // An upper bound of the texel taps conservative estimation takes for one micro-triangle of a triangle whose longest
  // edge needs `texelLevel` (ceil(log2(longest edge in texels))) when the triangle is cut at `level`.
  // A micro-triangle edge is then at most 2^(texelLevel - level) texels, its bounding box at most that per axis, and
  // the footprint (OpacityMicromapManager::calculateNumTexelsPerMicroTriangle) adds up to a texel on each side.
  inline uint32_t maxTapsPerMicroTriangle(uint32_t texelLevel, uint32_t level) {
    const uint32_t shift = texelLevel > level ? std::min<uint32_t>(texelLevel - level, 15u) : 0u;
    const uint32_t edge = 1u << shift;
    return (edge + 2u) * (edge + 2u);
  }

  // The lowest level in [minLevel, maxLevel] at which at least minValidFraction of the triangles stay within maxTaps
  // texel taps per micro-triangle. A mesh below that is rejected (rtx.opacityMicromap.building.conservativeEstimation.
  // minValidOMMTrianglesInMeshPercentage), so a size cap must not push it there. trianglesPerTexelLevel[b] counts the
  // triangles whose longest edge needs level b. Returns maxLevel when no level qualifies or there are no triangles.
  inline uint32_t lowestLevelWithinTaps(const uint32_t* trianglesPerTexelLevel, uint32_t numBins, uint32_t maxTaps,
                                        float minValidFraction, uint32_t minLevel, uint32_t maxLevel) {
    uint64_t total = 0;
    for (uint32_t b = 0; b < numBins; b++) {
      total += trianglesPerTexelLevel[b];
    }
    if (total == 0 || minLevel >= maxLevel) {
      return maxLevel;
    }
    for (uint32_t level = minLevel; level < maxLevel; level++) {
      uint64_t valid = 0;
      for (uint32_t b = 0; b < numBins; b++) {
        if (maxTapsPerMicroTriangle(b, level) <= maxTaps) {
          valid += trianglesPerTexelLevel[b];
        }
      }
      if (double(valid) >= double(minValidFraction) * double(total)) {
        return level;
      }
    }
    return maxLevel;
  }

  // Whether the budget can ever hold a mesh's micromap at a level. The bake reserves two bits per micro-triangle for the
  // baked array and as much for the micromap, and its micro-triangle count has to fit in 32 bits.
  inline bool canEverFit(uint32_t numTriangles, uint32_t level, uint64_t budgetBytes) {
    const uint64_t microTriangles = uint64_t(numTriangles) << (2 * level);
    return microTriangles <= UINT32_MAX && microTriangles / 2 <= budgetBytes;
  }

  // The level a mesh is baked at: the size cap (rtx.opacityMicromap.cache.maxItemSizeMB) lowers the wanted level, but
  // not below the tap floor, where the mesh would be rejected and get no micromap at all.
  // A mesh the budget can never hold at that floor takes the size-capped level all the same. Otherwise it would wait
  // for memory for good, and every frame it waits evicts idle micromaps.
  inline uint32_t resolveLevel(uint32_t numTriangles, uint32_t wantedLevel, uint32_t sizeCappedLevel, uint32_t tapFloorLevel,
                               uint64_t budgetBytes) {
    const uint32_t level = std::max(sizeCappedLevel, std::min(tapFloorLevel, wantedLevel));
    return canEverFit(numTriangles, level, budgetBytes) ? level : sizeCappedLevel;
  }

  // ---- Bake queue ----

  // The queue bakes the smallest meshes first, which gets the most meshes done per frame. While new small requests
  // keep arriving (a moving camera), a large mesh would never reach the front. The request that has waited longest
  // gets this share of the frame's bake budget first, so every mesh finishes in bounded time.
  constexpr uint32_t kOldestRequestBudgetShareNumerator = 1;
  constexpr uint32_t kOldestRequestBudgetShareDenominator = 2;
  // Only a request that has waited this many frames gets the share. Younger ones are still served in size order soon.
  constexpr uint32_t kOldestRequestMinWaitFrames = 60;

  inline uint32_t oldestRequestBudget(uint32_t frameBudget) {
    return uint32_t(uint64_t(frameBudget) * kOldestRequestBudgetShareNumerator / kOldestRequestBudgetShareDenominator);
  }

  inline bool waitedLongEnough(uint32_t currentFrame, uint32_t queuedFrame) {
    return currentFrame - queuedFrame >= kOldestRequestMinWaitFrames;
  }

  // Index of the entry with the oldest queued frame among the eligible ones, or `count` if none. Frames are compared by
  // age against currentFrame, so a frame counter that wrapped around still orders correctly.
  template<typename QueuedFrameAt, typename Eligible>
  inline uint32_t pickOldest(uint32_t count, uint32_t currentFrame, QueuedFrameAt queuedFrameAt, Eligible eligible) {
    uint32_t best = count;
    uint32_t bestAge = 0;
    for (uint32_t i = 0; i < count; i++) {
      // The age test comes first, because eligible() costs several lookups per entry of a long queue.
      const uint32_t age = currentFrame - queuedFrameAt(i);
      if ((best == count || age > bestAge) && eligible(i)) {
        best = i;
        bestAge = age;
      }
    }
    return best;
  }

  // ---- [OmmCoverage] log line ----

  // Why an instance is not an opacity micromap user (OpacityMicromapManager::calculateInstanceUsesOpacityMicromap).
  enum class NotUserReason : uint8_t {
    None = 0,           // a user, or not evaluated yet
    NoTexcoords,        // no texture coordinates, or texgen (baked terrain)
    Category,           // ignore-OMM, terrain or ignore-alpha category
    SecondaryRaysOnly,  // only secondary rays see it
    MaterialType,       // translucent or other material without an alpha test: never a user
    NoOpacityTexture,
    GeometryMismatch,   // input and modified geometry differ, or no triangles
    NotAlphaTested,     // fully opaque or blended: never a user
    Scrolling,          // the texture scrolls, and a micromap bakes one texture position
    Animated,           // sprite-sheet animated (rtx.opacityMicromap.buildRequests.enableAnimatedInstances)
    ParticlesOff,       // rtx.opacityMicromap.buildRequests.enableParticles
    TFactorOpaque,      // tFactor alpha decides the test: no per-texel data needed
    SoftwareBillboard,  // rtx.alphaBake.softwareOmm does not support split billboards
    ViewModelCopy,      // view-model copy of an instance that has its own micromap
    SwaysInWind,        // its own BLAS follows the wind (rtx.windDeform), and a BLAS with a micromap cannot be refit
    Count
  };

  // Where an alpha-tested instance's triangles stand.
  enum class Stage : uint8_t {
    Ready,          // micromap built and bound by a BLAS
    ReadyNotBound,  // built, no BLAS has bound it yet
    Building,       // baked, waiting for the micromap build
    Baking,         // bake started, spread over frames
    Queued,         // in the bake queue, footprints ready, not started
    WaitTexels,     // in the bake queue, texel footprints not computed yet (instance-update events compute them)
    Parked,         // partly baked, no instance links it at the moment (not in the queue)
    Filtered,       // the request filter has not passed it yet (buildRequests.minNumRequests / minNumFramesRequested)
    Blacklisted,    // baking or building failed or was rejected for this source
    NotRequested,   // eligible, no request registered (throttled, textures not resident, statistics table full, new)
    NotUser,        // alpha-tested but excluded (see NotUserReason)
    Count
  };

  inline const char* stageName(Stage s) {
    switch (s) {
    case Stage::Ready: return "ready";
    case Stage::ReadyNotBound: return "readyNotBound";
    case Stage::Building: return "building";
    case Stage::Baking: return "baking";
    case Stage::Queued: return "queued";
    case Stage::WaitTexels: return "waitTexels";
    case Stage::Parked: return "parked";
    case Stage::Filtered: return "filtered";
    case Stage::Blacklisted: return "blacklisted";
    case Stage::NotRequested: return "notRequested";
    case Stage::NotUser: return "notUser";
    default: return "?";
    }
  }

  inline const char* notUserReasonName(NotUserReason r) {
    switch (r) {
    case NotUserReason::None: return "none";
    case NotUserReason::NoTexcoords: return "noTexcoords";
    case NotUserReason::Category: return "category";
    case NotUserReason::SecondaryRaysOnly: return "secondaryOnly";
    case NotUserReason::MaterialType: return "material";
    case NotUserReason::NoOpacityTexture: return "noOpacityTexture";
    case NotUserReason::GeometryMismatch: return "geometry";
    case NotUserReason::NotAlphaTested: return "notAlphaTested";
    case NotUserReason::Scrolling: return "scrolling";
    case NotUserReason::Animated: return "animated";
    case NotUserReason::ParticlesOff: return "particlesOff";
    case NotUserReason::TFactorOpaque: return "tFactor";
    case NotUserReason::SoftwareBillboard: return "softwareBillboard";
    case NotUserReason::ViewModelCopy: return "viewModelCopy";
    case NotUserReason::SwaysInWind: return "sways";
    default: return "?";
    }
  }

  // Reasons that say the instance has no alpha test to speed up: left out of the alpha-tested totals.
  inline bool isOutsideAlphaTest(NotUserReason r) {
    return r == NotUserReason::MaterialType || r == NotUserReason::NotAlphaTested || r == NotUserReason::TFactorOpaque ||
           r == NotUserReason::ViewModelCopy;
  }

  // Triangle totals of alpha-tested instances, per stage, per not-user reason and, for the ones still in the bake
  // pipeline, per size of the mesh they wait on.
  struct Tally {
    static constexpr uint32_t kNumSizeBins = 3;  // mesh triangles <= 256, <= 4096, more
    uint64_t instances = 0;
    uint64_t triangles = 0;
    uint64_t trianglesPerStage[uint32_t(Stage::Count)] = {};
    uint64_t instancesPerStage[uint32_t(Stage::Count)] = {};
    uint64_t trianglesPerNotUserReason[uint32_t(NotUserReason::Count)] = {};
    uint64_t pendingTrianglesPerSize[kNumSizeBins] = {};

    static uint32_t sizeBin(uint32_t meshTriangles) {
      return meshTriangles <= 256 ? 0u : meshTriangles <= 4096 ? 1u : 2u;
    }

    static bool isPending(Stage s) {
      return s == Stage::Building || s == Stage::Baking || s == Stage::Queued || s == Stage::WaitTexels || s == Stage::Parked;
    }

    void add(Stage s, uint64_t prims, uint32_t meshTriangles, NotUserReason reason = NotUserReason::None) {
      instances++;
      triangles += prims;
      trianglesPerStage[uint32_t(s)] += prims;
      instancesPerStage[uint32_t(s)]++;
      if (s == Stage::NotUser) {
        trianglesPerNotUserReason[uint32_t(reason)] += prims;
      }
      if (isPending(s)) {
        pendingTrianglesPerSize[sizeBin(meshTriangles)] += prims;
      }
    }

    uint64_t covered() const {
      return trianglesPerStage[uint32_t(Stage::Ready)] + trianglesPerStage[uint32_t(Stage::ReadyNotBound)];
    }
  };
}
