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

// What the ray views (rtx_ray_views.h) read from the ray tracing scene of a frame.

#include <algorithm>

#include "rtx_accel_manager.h"
#include "rtx_instance_manager.h"
#include "rtx_opacity_micromap_manager.h"
#include "rtx_options.h"
#include "rtx/pass/ray_views/ray_view_args.h"

namespace dxvk {

  static_assert(uint32_t(RayTreeKind::Count) == RAY_VIEW_TREE_KINDS);

  namespace {

    // Returns whether a tree was built with the micromap of the instance's opacity texture.
    bool hasBoundMicromap(const PooledBlas& blas, bool merged, const RtInstance& instance) {
      if (!merged) {
        return blas.opacityMicromapSourceHash != kEmptyHash;
      }
      if (!blas.hasOmm || !OpacityMicromapManager::usesOpacityMicromap(instance)) {
        return false;
      }
      // Without the held micromaps, and for split billboards, which have one micromap for each quad, the tree does not
      // say which of its surfaces have one.
      if (blas.boundOmms.empty() || OpacityMicromapManager::usesSplitBillboardOpacityMicromap(instance)) {
        return true;
      }
      const XXH64_hash_t hash = OpacityMicromapManager::getOpacityMicromapHash(instance);
      return std::any_of(blas.boundOmms.begin(), blas.boundOmms.end(),
                         [hash](const PooledBlas::BoundOmm& omm) { return omm.hash == hash; });
    }

  }

  const AccelManager::CachedBucketState* AccelManager::findBucketOf(RtInstance* instance) const {
    uint32_t index = UINT32_MAX;
    if (m_bucketIndexMapInUse) {
      const auto found = m_instanceBucketIndex.find(instance);
      index = found != m_instanceBucketIndex.end() ? found->second : UINT32_MAX;
    } else {
      index = findCachedBucketOf(instance);
    }
    return index < m_cachedBuckets.size() && !m_cachedBuckets[index].invalidated ? &m_cachedBuckets[index] : nullptr;
  }

  RayTreeKind AccelManager::treeKindOf(const RtInstance& instance, const CachedBucketState* bucket) const {
    if (bucket != nullptr) {
      return bucket->key.isVolatile ? RayTreeKind::Moving : RayTreeKind::Merged;
    }
    const BlasEntry* entry = instance.getBlas();
    if (entry == nullptr) {
      return RayTreeKind::Own;
    }
    if (entry->input.getSkinningState().numBones != 0 || entry->deforming) {
      return RayTreeKind::Moving;
    }
    const RtSurface& surface = instance.surface;
    if (surface.objectToWorld != surface.prevObjectToWorld) {
      return RayTreeKind::Moving;
    }
    if (surface.instancesToObject != nullptr || entry->getLinkedInstances().size() > 1) {
      return RayTreeKind::Repeated;
    }
    // A mesh keeps its own tree for a while after it moved. The color stays with it for that time.
    const uint32_t frame = m_device->getCurrentFrameId();
    const uint32_t moved = entry->frameLastInstanceMoved;
    const uint32_t hold = RtxOptions::ownBlasForMovedInstancesFrames() * entry->accelMoveHoldMult;
    return moved != kInvalidFrameIndex && moved <= frame && frame - moved < hold ? RayTreeKind::Moving : RayTreeKind::Own;
  }

  void AccelManager::describeSurfaceTrees(std::vector<uint32_t>& descriptions) const {
    descriptions.resize(m_reorderedSurfaces.size());
    const RtInstance* previous = nullptr;
    uint32_t description = 0;
    for (size_t slot = 0; slot < m_reorderedSurfaces.size(); ++slot) {
      RtInstance* instance = m_reorderedSurfaces[slot];
      // The placements of a repeated mesh are one instance with many slots.
      if (instance != previous) {
        previous = instance;
        const CachedBucketState* bucket = findBucketOf(instance);
        const BlasEntry* entry = instance->getBlas();
        const PooledBlas* blas = bucket != nullptr ? bucket->assignedBlas.ptr() : (entry != nullptr ? entry->dynamicBlas.ptr() : nullptr);
        description = uint32_t(treeKindOf(*instance, bucket)) << RAY_VIEW_SURFACE_KIND_SHIFT;
        if (blas != nullptr) {
          description |= uint32_t(XXH3_64bits(&blas->accelerationStructureReference, sizeof(blas->accelerationStructureReference))) << RAY_VIEW_SURFACE_SHADE_SHIFT;
          description |= hasBoundMicromap(*blas, bucket != nullptr, *instance) ? RAY_VIEW_SURFACE_HAS_MICROMAP : 0u;
        }
      }
      descriptions[slot] = description;
    }
  }

}
