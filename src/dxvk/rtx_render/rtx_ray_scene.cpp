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
#include "rtx_point_instancer_system.h"
#include "rtx_scene_manager.h"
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

    // Returns a hash that names the mesh in every run of the game. It is the number that the [AccelDirty] line shows.
    uint64_t hashOfMesh(const RasterGeometry& geometry) {
      return geometry.externalMesh != nullptr
        ? reinterpret_cast<uint64_t>(geometry.externalMesh)
        : uint64_t(geometry.hashes[HashComponents::VertexPosition]);
    }

    void setBounds(RaySceneBox& box, const AxisAlignedBoundingBox& bounds) {
      for (uint32_t axis = 0; axis < 3; ++axis) {
        box.min[axis] = bounds.minPos[axis];
        box.max[axis] = bounds.maxPos[axis];
      }
    }

    // Returns the box of one placement of an instance's mesh.
    RaySceneBox boxOfMesh(const RtInstance& instance, const Matrix4& objectToWorld) {
      const BlasEntry& entry = *instance.getBlas();
      const RasterGeometry& geometry = entry.input.getGeometryData();
      RaySceneBox box;
      if (geometry.boundingBox.isValid()) {
        setBounds(box, geometry.boundingBox.getTransformedBox(objectToWorld));
        const bool changesShape = entry.input.getSkinningState().numBones != 0 || entry.deforming;
        box.bounds = changesShape ? RayBoxBounds::Approximate : RayBoxBounds::Exact;
      } else {
        const Vector3 position = objectToWorld[3].xyz();
        setBounds(box, { position, position });
      }
      box.meshes = 1;
      box.triangles = entry.modifiedGeometryData.calculatePrimitiveCount();
      box.hash = hashOfMesh(geometry);
      return box;
    }

    // Adds a mesh to the box of its merged tree.
    void addMesh(RaySceneBox& tree, const RaySceneBox& mesh) {
      if (mesh.bounds != RayBoxBounds::Unknown) {
        for (uint32_t axis = 0; axis < 3; ++axis) {
          const bool first = tree.bounds == RayBoxBounds::Unknown;
          tree.min[axis] = first ? mesh.min[axis] : std::min(tree.min[axis], mesh.min[axis]);
          tree.max[axis] = first ? mesh.max[axis] : std::max(tree.max[axis], mesh.max[axis]);
        }
        const bool exact = mesh.bounds == RayBoxBounds::Exact && (tree.meshes == 0 || tree.bounds == RayBoxBounds::Exact);
        tree.bounds = exact ? RayBoxBounds::Exact : RayBoxBounds::Approximate;
      } else if (tree.bounds == RayBoxBounds::Exact) {
        // The tree is larger than its known meshes.
        tree.bounds = RayBoxBounds::Approximate;
      }
      tree.meshes += 1;
      tree.triangles += mesh.triangles;
      tree.hash += XXH3_64bits(&mesh.hash, sizeof(mesh.hash));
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
    descriptions.resize(m_surfaceTable.slotCount());
    const RtInstance* previous = nullptr;
    uint32_t description = 0;
    for (size_t r = 0; r < m_surfaceTable.runCount(); ++r) {
      RtInstance* instance = m_surfaceTable.instances[r];
      // The parts of a split mesh are one instance with a run for each part.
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
      const slot_ranges::SlotRun& run = m_surfaceTable.runs()[r];
      std::fill_n(descriptions.begin() + run.first, run.count, description);
    }
  }

  void AccelManager::collectRaySceneBoxes(const Vector3& cameraPosition, const std::unordered_set<const RtInstance*>* liveInstances,
                                          RaySceneBoxes& boxes) const {
    const bool separateEffects = RtxOptions::enableSeparateUnorderedApproximations();
    const auto isUsable = [liveInstances](const RtInstance* instance) {
      return (liveInstances == nullptr || liveInstances->count(instance) != 0) && instance->getBlas() != nullptr;
    };
    const auto addTree = [&boxes](RaySceneBox& box) {
      box.tree = uint32_t(boxes.trees.size());
      boxes.trees.push_back(box);
    };

    for (const CachedBucketState& bucket : m_cachedBuckets) {
      if (bucket.invalidated) {
        continue;
      }
      RaySceneBox tree;
      tree.kind = bucket.key.isVolatile ? RayTreeKind::Moving : RayTreeKind::Merged;
      tree.isEffect = bucket.isUnordered && separateEffects;
      for (const RtInstance* instance : bucket.instances) {
        if (!isUsable(instance)) {
          continue;
        }
        RaySceneBox mesh = boxOfMesh(*instance, instance->surface.objectToWorld);
        mesh.kind = tree.kind;
        mesh.isEffect = tree.isEffect;
        mesh.tree = uint32_t(boxes.trees.size());
        addMesh(tree, mesh);
        boxes.mergedMeshes.push_back(mesh);
      }
      if (tree.meshes != 0) {
        addTree(tree);
      }
    }

    const float cullingRadius = RtxPointInstancerSystem::getCullingRadius();
    for (size_t r = 0; r < m_surfaceTable.runCount(); ++r) {
      RtInstance* instance = m_surfaceTable.instances[r];
      // The parts of a split mesh are one instance with a run for each part.
      if (r != 0 && m_surfaceTable.instances[r - 1] == instance) {
        continue;
      }
      if (!isUsable(instance) || instance->getVkInstance().mask == 0 || instance->getBlas()->dynamicBlas == nullptr ||
          findBucketOf(instance) != nullptr) {
        continue;
      }
      const RtSurface& surface = instance->surface;
      const RayTreeKind kind = treeKindOf(*instance, nullptr);
      const bool isEffect = instance->usesUnorderedApproximations() && separateEffects;
      const bool isRepeated = surface.instancesToObject != nullptr;
      const bool cullable = RtxPointInstancerSystem::enable() && RtxPointInstancerSystem::isCullable(surface.instancesFromHost);
      // The placements of a repeated mesh share one run. It is shorter than their list when the surface table is full.
      const size_t placements = isRepeated ? std::min<size_t>(m_surfaceTable.runs()[r].count, surface.instancesToObject->size()) : 1;
      for (size_t placement = 0; placement < placements; ++placement) {
        const Matrix4 objectToWorld = isRepeated ? surface.objectToWorld * (*surface.instancesToObject)[placement] : surface.objectToWorld;
        if (isRepeated && cullable && length(objectToWorld[3].xyz() - cameraPosition) > cullingRadius) {
          continue;
        }
        RaySceneBox box = boxOfMesh(*instance, objectToWorld);
        box.kind = kind;
        box.isEffect = isEffect;
        addTree(box);
      }
    }

    // Billboards that turn to each ray are boxes without triangles. prepareSceneData appends them after the other effects.
    const auto& effects = m_mergedInstances[Tlas::Unordered];
    for (size_t i = m_mergedInstancesBaselineCount[Tlas::Unordered]; i < effects.size(); ++i) {
      const float (&transform)[3][4] = effects[i].transform.matrix;
      RaySceneBox box;
      for (uint32_t axis = 0; axis < 3; ++axis) {
        // The box reaches from -1 to 1 on each of its own axes.
        const float extent = std::abs(transform[axis][0]) + std::abs(transform[axis][1]) + std::abs(transform[axis][2]);
        box.min[axis] = transform[axis][3] - extent;
        box.max[axis] = transform[axis][3] + extent;
      }
      box.kind = RayTreeKind::Moving;
      box.bounds = RayBoxBounds::Exact;
      box.isEffect = true;
      box.meshes = 1;
      addTree(box);
    }
  }

  RaySceneOverlap AccelManager::measureBoxesOnRays(const std::unordered_set<const RtInstance*>* liveInstances, RaySceneBoxes& boxes,
                                                   RaySceneCamera& camera) const {
    const RtCamera& mainCamera = m_device->getCommon()->getSceneManager().getCamera();
    const Vector3 position = mainCamera.getPosition();
    const Vector3 forward = normalize(mainCamera.getDirection());
    const Vector3 right = normalize(mainCamera.getRight());
    const Vector3 up = normalize(mainCamera.getUp());
    for (uint32_t axis = 0; axis < 3; ++axis) {
      camera.position[axis] = position[axis];
      camera.forward[axis] = forward[axis];
      camera.right[axis] = right[axis];
      camera.up[axis] = up[axis];
    }
    camera.tanHalfHeight = std::tan(mainCamera.getFov() * 0.5f);
    camera.tanHalfWidth = camera.tanHalfHeight * mainCamera.getAspectRatio();

    collectRaySceneBoxes(position, liveInstances, boxes);
    return countBoxesOnRays(boxes.trees, camera);
  }

}
