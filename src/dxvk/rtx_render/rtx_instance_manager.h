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
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <string>
#include "../util/rc/util_rc_ptr.h"
#include "rtx_option.h"
#include "rtx_types.h"
#include "../util/util_vector.h"
#include "../util/util_flags.h"
#include "../util/util_matrix.h"
#include "rtx_camera_manager.h"
#include "dxvk_cmdlist.h"
#include "rtx_opacity_micromap_manager.h"

namespace dxvk 
{
class DxvkContext;
class DxvkDevice;
class ResourceCache;
struct LegacySurfaceDesc; // rtx_fork_material_derivation.h
class CameraManager;

// RtInstance defines a SceneObjects placement/parameterization within the current scene.
class RtInstance {
public:
  RtSurface surface;

  RtInstance() = delete;
  RtInstance(const uint64_t id, uint32_t instanceVectorId);
  RtInstance(const RtInstance& src, uint64_t id, uint32_t instanceVectorId);
#ifndef NDEBUG
  static void operator delete(void* ptr) noexcept;
  static void operator delete(void* ptr, std::size_t size) noexcept;
#endif

  uint64_t getId() const { return m_id; }
  uint32_t getVectorIdx() const { return m_instanceVectorId; }
  uint64_t getCacheIdentity() const { return m_cacheIdentity; }
  const VkAccelerationStructureInstanceKHR& getVkInstance() const { return m_vkInstance; }
  VkAccelerationStructureInstanceKHR& getVkInstance() { return m_vkInstance; }
  bool isObjectToWorldMirrored() const { return m_isObjectToWorldMirrored; }

  BlasEntry* getBlas() const { return m_linkedBlas; }
  const XXH64_hash_t& getMaterialHash() const { return m_materialHash; }
  const XXH64_hash_t& getMaterialDataHash() const { return m_materialDataHash; }
  const XXH64_hash_t& getTexcoordHash() const { return m_texcoordHash; }
  const XXH64_hash_t& getIndexHash() const { return m_indexHash; }
  const XXH64_hash_t calculateAntiCullingHash() const;
  Matrix4 getTransform() const { return transpose(dxvk::Matrix4(m_vkInstance.transform)); }
  const Matrix4& getPrevTransform() const { return surface.prevObjectToWorld; }
  Vector3 getWorldPosition() const { return Vector3{ m_vkInstance.transform.matrix[0][3], m_vkInstance.transform.matrix[1][3], m_vkInstance.transform.matrix[2][3] }; }
  const Vector3& getPrevWorldPosition() const { return surface.prevObjectToWorld.data[3].xyz(); }

  bool isCreatedThisFrame(uint32_t frameIndex) const { return frameIndex == m_frameCreated; }
  uint32_t getFrameCreated() const { return m_frameCreated; }
  // Young cluster buckets (rtx.accel.clusterYoungFrames).
  bool isCreatedWithinFrames(uint32_t frameIndex, uint32_t frames) const {
    return m_frameCreated != kInvalidFrameIndex && m_frameCreated <= frameIndex && frameIndex - m_frameCreated < frames;
  }

  // Particle-emitter spawn-discontinuity guard state (rtx.particles.enableDiscontinuityGuard).
  // velocityMovingAverage tracks the emitter's per-frame world translation. A one-frame motion that
  // deviates from it is flagged a discontinuity. Lives on the instance so it persists across frames
  // and is freed with the instance, no separate map or pruning needed.
  struct EmitterMotionState {
    Vector3 velocityMovingAverage = Vector3(0.f);
    uint32_t lastFrame = kInvalidFrameIndex;
    bool discontinuity = false;
  };
  // Lazily allocated on first use so only actual emitters fill the pointer, non-emitters keep it null.
  EmitterMotionState& getEmitterMotionState() const {
    if (!m_emitterMotionState) {
      m_emitterMotionState = std::make_unique<EmitterMotionState>();
    }
    return *m_emitterMotionState;
  }

  // Syncs surface and material data from a reference instance.
  // Preserves the persistent instance's identity (id, vector index) and lifecycle state.
  // Set preserveTransforms when the caller applies an absolute corrected transform afterward.
  // Leave it false before relative transforms, such as portal teleports.
  void updateFromReference(const RtInstance& src, bool preserveTransforms = true);

  // Bind a BLAS object to this instance and sync buffer indices/strides from its geometry data.
  void setBlas(BlasEntry& blas);

  // Syncs surface buffer indices and strides from the currently bound BLAS.
  // Called by setBlas() on initial bind or re-link, and by updateBufferCache()
  // when geometry buffer slots change mid-scene.
  void syncBufferIndicesFromBlas();

  // Sets current and previous transforms explicitly
  bool teleport(const Matrix4& objectToWorld);
  bool teleport(const Matrix4& objectToWorld, const Matrix4& prevObjectToWorld);
  // Changes all transform data from an old context to a new context (i.e. when an instance moves through a portal).
  void teleportWithHistory(const Matrix4& oldToNew);
  // rtx.accel.originTranslation: the whole scene was translated (origin shift). Same as teleport(objectToWorld,
  // prevObjectToWorld) but the BLAS is not marked dirty: AccelManager translates the merged BLAS holding it.
  void shiftOrigin(const Matrix4& objectToWorld, const Matrix4& prevObjectToWorld);
  
  // Move to the new transform and retain previous transforms as history (call the first time a transform changes per frame)
  bool move(const Matrix4& objectToWorld);
  // Move to the new transform without changing history (call if the transform is changed multiple times per frame)
  bool moveAgain(const Matrix4& objectToWorld);

  void setFrameCreated(const uint32_t frameIndex);
  // Returns if this is the first occurence in a given frame
  bool setFrameLastUpdated(const uint32_t frameIndex);
  uint32_t getFrameLastUpdated() const { return m_frameLastUpdated; } 
  uint32_t getFrameAge() const { return m_frameLastUpdated - m_frameCreated; }
  // Signal this object should be collected on the next GC pass
  void markForGarbageCollection() const;
  // Number of markForGarbageCollection calls so far (InstanceManager::garbageCollection uses it to
  // see whether removing instances marked others).
  static uint64_t gcMarkCount() { return s_gcMarkCount.load(std::memory_order_relaxed); }
  static std::atomic<uint64_t> s_gcMarkCount;
  // Returns true if a new camera type was registered
  bool registerCamera(CameraType::Enum cameraType, uint32_t frameIndex);
  bool isCameraRegistered(CameraType::Enum cameraType) const;
  void setCustomIndexBit(uint32_t oneBitMask, bool value);
  bool getCustomIndexBit(uint32_t oneBitMask) const;
  bool isHidden() const { return m_isHidden; }
  bool isSecondaryRaysOnly() const { return m_secondaryRaysOnly; }
  void setHidden(bool value) { m_isHidden = value; }
  // Returns true when the instance is alpha tested or blended and rtx.enableAlphaTest or rtx.enableAlphaBlend is off.
  // The external show paths of the retained scene and retained v2 must not show such an instance.
  bool hiddenByAlphaToggles() const;

  bool usesUnorderedApproximations() const { return m_isUnordered; }
  MaterialDataType getMaterialType() const {
    return m_materialType;
  }
  bool isOpaque() const;

  uint32_t getAlbedoOpacityTextureIndex() const { return m_albedoOpacityTextureIndex; }
  uint32_t getSamplerIndex() const { return m_samplerIndex; }
  uint32_t getSecondaryOpacityTextureIndex() const { return m_secondaryOpacityTextureIndex; }
  uint32_t getSecondarySamplerIndex() const { return m_secondarySamplerIndex; }

  // The cutout mask texture the instance holds a texture manager reference to (SceneManager::updateCutout).
  // Renderer-made copies hold no reference, like their surface material: they skip onInstanceDestroyed
  // and take the mask index from their original on every update.
  uint32_t getRetainedCutoutMask() const { return m_retainedCutoutMask; }
  void setRetainedCutoutMask(uint32_t textureIndex) { m_retainedCutoutMask = textureIndex; }

  bool isAnimated() const {
    return m_isAnimated;
  }
  void setSurfaceIndex(uint32_t surfaceIndex) {
    m_surfaceIndex = surfaceIndex;
  }
  uint32_t getSurfaceIndex() const {
    return m_surfaceIndex;
  }
  void setPreviousSurfaceIndex(uint32_t surfaceIndex) {
    m_previousSurfaceIndex = surfaceIndex;
  }
  uint32_t getPreviousSurfaceIndex() const {
    return m_previousSurfaceIndex;
  }
  OpacityMicromapInstanceData& getOpacityMicromapInstanceData() { return m_opacityMicromapInstanceData; }
  const OpacityMicromapInstanceData& getOpacityMicromapInstanceData() const { return m_opacityMicromapInstanceData; }

uint32_t getFirstBillboardIndex() const { return m_firstBillboard; }
  uint32_t getBillboardCount() const { return m_billboardCount; }

  VkGeometryFlagsKHR getGeometryFlags() const { return m_geometryFlags; }

  template<typename... InstanceCategories>
  bool testCategoryFlags(InstanceCategories... cat) const { return m_categoryFlags.any(cat...); }
  CategoryFlags getCategoryFlags() const { return m_categoryFlags; }

  bool isViewModel() const;
  bool isViewModelNonReference() const;
  bool isViewModelReference() const;
  bool isViewModelVirtual() const;
  bool isSubsurface() const { return m_isSubsurface; }
  bool isCreatedByRenderer() const { return m_isCreatedByRenderer; }
  bool isPlayerModelInstance() const { return m_isPlayerModel; }

  // Returns true if this instance has been modified since the last BLAS build
  // (transform, material, or geometry change).  New instances default to dirty.
  bool isBlasDirty() const { return m_blasDirty; }
  void clearBlasDirty() { m_blasDirty = false; }
  bool isBillboardGeometryDirty() const { return m_billboardGeometryDirty; }
  void clearBillboardGeometryDirty() { m_billboardGeometryDirty = false; }

  bool isMarkedForGC() const { return m_isMarkedForGC; }

  PrimInstanceOwner& getPrimInstanceOwner() { return m_primInstanceOwner; }
  
  void printDebugInfo() const;

  // rtx.incrementalBucketBookkeeping: uid of the AccelManager merged-bucket cache entry this
  // instance was last placed in (0 = none). Only AccelManager reads or writes it; it is not
  // copied by copyInstanceDataFrom, so a clone starts outside every bucket.
  uint64_t getAccelBucketUid() const { return m_accelBucketUid; }
  void setAccelBucketUid(uint64_t uid) { m_accelBucketUid = uid; }

  // rtx.retainedPinSteadyEntries: the retained handle whose replay pinned this instance, and the
  // SceneManager pin generation it was pinned in (stale generations mean "not pinned"). Only
  // SceneManager reads or writes these; not copied by copyInstanceDataFrom.
  uint64_t getRetainedPinHandle() const { return m_retainedPinHandle; }
  uint64_t getRetainedPinGeneration() const { return m_retainedPinGeneration; }
  void setRetainedPin(uint64_t handle, uint64_t generation) {
    m_retainedPinHandle = handle;
    m_retainedPinGeneration = generation;
  }

  // The retained handle of the scene entry that owns this instance (0 = none). Only
  // RetainedScene reads or writes it; not copied by copyInstanceDataFrom.
  uint64_t getSceneOwnedHandle() const { return m_sceneOwnedHandle; }
  void setSceneOwnedHandle(uint64_t handle) { m_sceneOwnedHandle = handle; }

  // The meshes the instance's world-space vertices hold, for scene captures (SceneDraw::placedMeshes). Null without any.
  const std::shared_ptr<const PlacedMeshes>& getPlacedMeshes() const { return m_placedMeshes; }

private:
  uint64_t m_accelBucketUid = 0;
  uint64_t m_retainedPinHandle = 0;
  uint64_t m_retainedPinGeneration = 0;
  uint64_t m_sceneOwnedHandle = 0;

  Matrix4 calcFirstInstanceObjectToWorld() {
    if (surface.instancesToObject) {
      return surface.objectToWorld * (*surface.instancesToObject)[0]; 
    }
    return surface.objectToWorld;
  }
  void copyInstanceDataFrom(const RtInstance& src);
  void onTransformChanged();
  friend class InstanceManager;

  // Unique ID of the RtInstance.
  // Sentinel value UINT64_MAX indicates that such RtInstance is a "virtual" instance, and is ignored by some features,
  // most notably the GameCapturer
  const uint64_t m_id;
  mutable uint32_t m_instanceVectorId; // Index within instance vector in instance manager
  const uint64_t m_cacheIdentity; // Unique per allocation; used to detect raw-pointer ABA in acceleration-structure caches

  mutable uint32_t m_frameLastUpdated = kInvalidFrameIndex;
  mutable uint32_t m_frameCreated = kInvalidFrameIndex;

  // Particle-emitter spawn-discontinuity guard state, lazily allocated (null for non-emitter instances).
  // Persistent lifecycle state, intentionally not synced in copyInstanceDataFrom.
  mutable std::unique_ptr<EmitterMotionState> m_emitterMotionState;

  Flags<CameraType::Enum> m_seenCameraTypes;  // Camera types with which the instance has been originally rendered with

  MaterialDataType m_materialType = MaterialDataType::Invalid;
  uint32_t m_albedoOpacityTextureIndex = kSurfaceMaterialInvalidTextureIndex;
  uint32_t m_samplerIndex = kSurfaceMaterialInvalidTextureIndex;
  uint32_t m_secondaryOpacityTextureIndex = kSurfaceMaterialInvalidTextureIndex;
  uint32_t m_secondarySamplerIndex = kSurfaceMaterialInvalidTextureIndex;
  // Not copied by copyInstanceDataFrom: a copy holds no reference of its own.
  uint32_t m_retainedCutoutMask = kSurfaceMaterialInvalidTextureIndex;

  uint32_t m_surfaceIndex;        // Material surface index for reordered surfaces by AccelManager
  uint32_t m_previousSurfaceIndex;

  // Object with Opacity Micromap per-instance data maintained by Opacity Micromap Manager.
  // Stored in instance object to avoid indirection of looking it up for an instance
  OpacityMicromapInstanceData m_opacityMicromapInstanceData;

  // Extra instance meta data needed for Opacity Micromap Manager, generally describes if animated spritesheets are in use
// on a given instance (though the applicability to OMMs are only relevant for Opaque and Ray Portal materials currently
// where cutout opacity can be animated, translucent materials do not have any relation right now to OMMs).
  bool m_isAnimated = false;
  // SceneDraw::identityKey of the draw that last updated the instance, and its legacy material hash.
  uint64_t m_identityKey = 0;
  XXH64_hash_t m_legacyMaterialHash = 0;
  std::shared_ptr<const PlacedMeshes> m_placedMeshes;

  mutable bool m_isMarkedForGC = false;

  bool m_isHidden = false;
  bool m_isPlayerModel = false;
  // Camera rays skip the instance (SceneDraw::secondaryRaysOnly, applied in refreshBillboardsForCurrentFrame).
  bool m_secondaryRaysOnly = false;
  bool m_isWorldSpaceUI = false;
  bool m_isUnordered = false;
  bool m_isObjectToWorldMirrored = false;
  bool m_isCreatedByRenderer = false;
  bool m_isSubsurface = false;
  bool m_blasDirty = true;  // Needs reprocessing in mergeInstancesIntoBlas; starts dirty for new instances
  bool m_billboardGeometryDirty = true;  // Needs initial geometry info generation for billboard-derived layout
  BlasEntry* m_linkedBlas = nullptr;
  XXH64_hash_t m_materialHash = kEmptyHash;
  XXH64_hash_t m_materialDataHash = kEmptyHash;
  XXH64_hash_t m_texcoordHash = kEmptyHash;
  XXH64_hash_t m_indexHash = kEmptyHash;
  VkAccelerationStructureInstanceKHR m_vkInstance;
  VkGeometryFlagsKHR m_geometryFlags = 0;
  uint32_t m_firstBillboard = 0;
  uint32_t m_billboardCount = 0;

  CategoryFlags m_categoryFlags;


  // This can be used to access all lights and instances that originate from the same draw call.
  // Left as nullptr if the draw call does not have replacement data.
  PrimInstanceOwner m_primInstanceOwner;

public:
  bool isFrontFaceFlipped = false;

  std::vector<uint32_t> billboardIndices;
  std::vector<uint32_t> indexOffsets;
};

// Optional notification callbacks that can be implemented to "opt-in" to InstanceManager events
struct InstanceEventHandler {
  void* eventHandlerOwnerAddress;

  // Callback triggered whenever a new instance has been added to the database
  std::function<void(RtInstance&)> onInstanceAddedCallback;
  // Callback triggered whenever instance metadata is updated - the boolean flags 
  //   signal if the transform and/or vertex positions have changed (respectively).
  // The MaterialData pointer is non-null on the dynamic update path and null on the
  // preserve path (RtInstance::surface.isPreservePath is set iff the pointer is null).
  // Handlers must null-check or short-circuit on isPreservePath before reading material.
  std::function<void(RtInstance&, const SceneDraw& drawCall, const MaterialData*, bool, bool, bool)> onInstanceUpdatedCallback;
  // Callback triggered whenever an instance has been removed from the database
  std::function<void(RtInstance&)> onInstanceDestroyedCallback;

  InstanceEventHandler() = delete;
  InstanceEventHandler(void* _eventHandlerOwnerAddress) : eventHandlerOwnerAddress(_eventHandlerOwnerAddress) { }
};

struct IntersectionBillboard {
  Vector3 center;
  Vector3 xAxis;
  float width;
  Vector3 yAxis;
  float height;
  Vector2 xAxisUV;
  Vector2 yAxisUV;
  Vector2 centerUV;
  uint32_t vertexColor;
  uint32_t instanceMask;
  const RtInstance* instance;
  XXH64_hash_t texCoordHash;
  XXH64_hash_t vertexOpacityHash;
  bool allowAsIntersectionPrimitive;
  bool isBeam; // if true, the billboard's Y axis is fixed and the billboard is free to rotate around it
  bool isCameraFacing; // if true, the billboard should always orient the normal toward the camera, don't use the transform matrix
  bool hasMaterialTextureAxes = false; // if true, the shading frame comes from the UV axes, which a material control has scaled, rotated or mirrored
};

// InstanceManager is responsible for maintaining the active set of scene instances
//  and the GPU buffers which are required by VK for instancing.
class InstanceManager : public CommonDeviceObject {
  // RetainedScene predicts the alpha state (unordered / decal) before it creates an instance.
  friend class RetainedScene;
  friend class TransientLane;
public:
  InstanceManager(InstanceManager const&) = delete;
  InstanceManager& operator=(InstanceManager const&) = delete;

  InstanceManager(DxvkDevice* device, ResourceCache* pResourceCache);
  ~InstanceManager();

  RTX_OPTION("rtx.worldSpaceCapture", std::string, pickPixels, "",
             "Diagnostic: logs the surface under each listed pixel of the output image, as x,y pairs separated by semicolons, "
             "for example 150,540;300,470. Each line gives the instance's mesh identity key, geometry hash and material hash, "
             "or says that the surface has no mesh identity record. Turn on rtx.worldSpaceCapture.logMeshIdentity too, so the "
             "key leads to the identity line with the mesh's shaders and bounds. Keep the camera still: the surface is looked "
             "up a few frames after the picture is taken. Empty logs nothing.");
  RTX_OPTION("rtx.worldSpaceCapture", float, pickIntervalSeconds, 5.f,
             "Seconds between two rounds of rtx.worldSpaceCapture.pickPixels.");

  // For frontends: the alpha state an instance of this draw would get (unordered / decal),
  // before handing the draw to the scene.
  static RtSurface::AlphaState predictAlphaState(const SceneDraw& drawCall, const MaterialData& materialData) {
    return calculateAlphaState(drawCall, materialData);
  }

  // Return a list of instances currently active in the scene
  const std::vector<RtInstance*>& getInstanceTable() const { return m_instances; }

  // Returns the active number of instances in scene
  const uint32_t getActiveCount() const { return m_instances.size(); }

  // True when a view-model or player-model instance updated this frame uses a translucent
  // material. Those carry dynamic mask bits instead of OBJECT_MASK_TRANSLUCENT, so a primary NEE ray can still reach
  // them with rtx.enableDirectTranslucentShadows off. Scans only the (short) view-model and player-model lists.
  bool hasTranslucentDynamicInstance(uint32_t frameId) const;

  // Returns a monotonically increasing token used only for equality checks by
  // acceleration-structure caches.  It is bumped for changes that affect BLAS
  // or TLAS membership/build inputs: instance add/remove, transform changes
  // baked into merged BLASes, material or bucket-key changes, geometry/build
  // range changes, and external systems invalidating AS bindings.
  uint64_t getSceneGeneration() const { return m_sceneGeneration; }

  // Notify that acceleration structures must be reconsidered.  Per-frame GPU
  // surface-data refreshes (previous-frame indices/transforms, surface mapping,
  // prefix sums) do not need this notification when BLAS/TLAS inputs are stable.
  void notifySceneChanged() { ++m_sceneGeneration; }

  // rtx.incrementalBucketBookkeeping: called for every RtInstance right before its memory is
  // freed, renderer-created clones included (those never fire onInstanceDestroyed). The accel
  // manager uses it to invalidate the merged bucket holding the instance, which replaces a
  // per-frame hash set of all live instances.
  void setInstanceFreedHook(std::function<void(RtInstance*)> hook) { m_instanceFreedHook = std::move(hook); }

  // Hides or shows an instance from outside the draw path (a Remix API host hiding a
  // retained instance) and makes the acceleration-structure caches notice: a cached
  // merged bucket holding it is dirtied and the unchanged-scene fast path is skipped.
  // The next full update of the instance recomputes the hidden state from its
  // categories, so a caller that wants it to stay hidden must re-apply it.
  void setInstanceHiddenExternally(RtInstance& instance, bool hidden);

  // A transform-only change of an instance whose draw state is otherwise unchanged.
  // Does for the instance what updateInstance does when only objectToWorld differs -- history (the
  // previous transform becomes the old current one), the static flag, the BLAS-dirty flag, the
  // moved-geometry frame and the scene generation (only if the transform really changed) -- without
  // re-deriving material, flags, mask or billboards. The instance is left off the preserve path for
  // this frame, as updateInstance leaves it, so the next preserve re-syncs its history.
  // Refuses (returns false, changes nothing) when the result would differ from updateInstance in
  // anything else: a world-space UI background offset, a mirroring change, or an instance already
  // updated this frame. A host-instanced (point instancer) instance is accepted: its per-instance
  // transforms are relative to objectToWorld and read per frame by the point-instancer batches.
  // worldSpaceUiOffset is RtxOptions::worldSpaceUiBackgroundOffset(), read once by the caller.
  // notifyScene=false leaves the scene-generation bump to the caller (one bump for a batch; *outMoved
  // says whether one is due). Touches only the instance and its BlasEntry's frameLastInstanceMoved
  // (same value from every caller), so distinct instances may be relocated on different threads with
  // notifyScene=false.
  bool relocateExternally(RtInstance& instance, const Matrix4& objectToWorld, CameraType::Enum cameraType,
                          float worldSpaceUiOffset, bool notifyScene, bool* outMoved);

  void onFrameEnd();

  // Optional notification callbacks that can be implemented to "opt-in" to InstanceManager events
  void addEventHandler(const InstanceEventHandler& events) {
    m_eventHandlers.push_back(events);
  }
  size_t getEventHandlerCount() const {
    return m_eventHandlers.size();
  }
  
  void removeEventHandler(void* eventHandlerOwnerAddress);

  // Clear all instances currently tracked by manager
  void clear();

  // Clean up instances which are deemed as no longer required
  // parallelScan: rtx.parallelScenePrepScans.
  void garbageCollection(bool parallelScan = false);
  
  // Takes a scene object entry (blas + drawcall) and generates/finds the instance data internally
  // alphaOverride / legacyOverride, when set (a frontend's MaterialTranslator through
  // ExternalDrawState), replace the alpha state and legacy surface state derived from drawCall.
  RtInstance* processSceneObject(
    const CameraManager& cameraManager, const RayPortalManager& rayPortalManager,
    BlasEntry& blas, const SceneDraw& drawCall, const MaterialData& materialData, RtInstance* existingInstance,
    const RtSurface::AlphaState* alphaOverride = nullptr, const LegacySurfaceDesc* legacyOverride = nullptr);

  // Binds a raytracing material to the specified instance.
  void bindMaterial(RtInstance& instance, const RtSurfaceMaterial& material);
  // Logs a frontend's mesh key with the geometry hash of its instance, once per pair.
  void logIdentity(uint64_t identityKey, XXH64_hash_t geometryHash, XXH64_hash_t materialHash);
  // rtx.worldSpaceCapture.pickPixels: logs the results that arrived and asks for the next round when it is due.
  void updatePicks();

  // Per-frame finalization shared by the dynamic and preserve paths:
  // re-registers the player-model / view-model candidate lists (cleared every onFrameEnd) and
  // dispatches onInstanceUpdated to listeners.
  // updateInstance() calls this at the end of its dynamic-state work; the preserve path calls
  // it directly with hasTransformChanged / hasPreviousPositions == false because the instance's
  // RtSurface (transform, vertex buffers) is reused as-is from the last dynamic update.
  // materialData is non-null on the dynamic path and null on the preserve path — see
  // onInstanceUpdatedCallback's contract above for the null-handling requirement.
  void preserveInstance(
      RtInstance& instance,
      const SceneDraw& drawCall,
      const MaterialData* materialData,
      bool hasTransformChanged = false,
      bool hasPreviousPositions = false,
      bool isFirstUpdateThisFrame = true,
      bool fireEvents = true);

  // Rebuild this instance's contribution to m_billboards (which is cleared every
  // frame in onFrameEnd) and update m_billboardCount / m_firstBillboard / blas
  // dirty bits accordingly. Mirrors the billboard block inside updateInstance so
  // both the dynamic and preserve draw paths leave billboard-backed unordered draws
  // (particles, beams) in the same state. Without this call, preserved
  // particles/beams keep stale m_firstBillboard offsets and produce no
  // intersection primitives for portal-space sampling.
  void refreshBillboardsForCurrentFrame(RtInstance& currentInstance,
                                        CameraType::Enum cameraType,
                                        const Vector3& cameraViewDirection);

  // Creates a copy of a reference instance and adds it to the instance pool
  // Temporary single frame instances generated every frame should disable valid id generation to avoid overflowing it
  RtInstance* createInstanceCopy(const RtInstance& reference, bool generateValidID = true);

  // Creates a view model instance from the reference and adds it to the instance pool
  RtInstance* createViewModelInstance(Rc<DxvkContext> ctx, const RtInstance& reference, const Matrix4d& perspectiveCorrection, const Matrix4d& prevPerspectiveCorrection);

  // Creates view model instances and their virtual counterparts
  void createViewModelInstances(Rc<DxvkContext> ctx, const CameraManager& cameraManager, const RayPortalManager& rayPortalManager);

  // Mean linear scale of this frame's view-model perspective correction (1 without one).
  float getViewModelDistanceScale() const { return m_viewModelDistanceScale; }
  // Whether this frame has a see-through surface of a view model that camera rays can hit, such as a scope's lens.
  bool hasSeeThroughViewModelLayers() const { return m_hasSeeThroughViewModelLayers; }

  void createPlayerModelVirtualInstances(Rc<DxvkContext> ctx, const CameraManager& cameraManager, const RayPortalManager& rayPortalManager);

  void findPortalForVirtualInstances(const CameraManager& cameraManager, const RayPortalManager& rayPortalManager);

  int getVirtualInstancePortalIndex() const { return m_virtualInstancePortalIndex; }
    
  // Creates ray portal virtual instances for viewModel instances for a closest portal within range
  void createRayPortalVirtualViewModelInstances(const std::vector<RtInstance*>& viewModelInstances, const CameraManager& cameraManager, const RayPortalManager& rayPortalManager);

  void resetSurfaceIndices();

  const std::vector<IntersectionBillboard>& getBillboards() const { return m_billboards; }

private:
  ResourceCache* m_pResourceCache;

  // Start at 1 to avoid using 0 - makes it easier to detect a 0 initialized RtInstance (which is invalid)
  uint64_t m_nextInstanceId = 1;

  std::vector<RtInstance*> m_instances; 
  uint64_t m_sceneGeneration = 0;
  // Mesh keys and geometry hashes already logged for SceneDraw::identityKey.
  std::unordered_set<uint64_t> m_loggedIdentities;
  // The number of those keys per geometry hash and per material hash.
  std::unordered_map<XXH64_hash_t, uint32_t> m_loggedPerMesh;
  std::unordered_map<XXH64_hash_t, uint32_t> m_loggedPerMaterial;
  // rtx.worldSpaceCapture.pickPixels: the picks the read-back returned, and the time and size of the last round.
  struct PickResult {
    Vector2i pixel;
    uint32_t value = 0;
    bool hit = false;
    // The render frame the pick was asked in.
    uint32_t frame = 0;
  };
  dxvk::mutex m_pickMutex;
  std::vector<PickResult> m_pickResults;
  uint32_t m_picksPending = 0;
  std::chrono::steady_clock::time_point m_lastPick;
  std::function<void(RtInstance*)> m_instanceFreedHook;
  std::vector<RtInstance*> m_viewModelCandidates;
  uint32_t m_viewModelCandidatesFrameId = kInvalidFrameIndex;
  // Mean linear scale of this frame's view-model perspective correction (1 without one).
  float m_viewModelDistanceScale = 1.0f;
  bool m_hasSeeThroughViewModelLayers = false;
  std::vector<RtInstance*> m_playerModelInstances;
  uint32_t m_playerModelInstancesFrameId = kInvalidFrameIndex;
  std::vector<IntersectionBillboard> m_billboards;

  RtInstance* targetInstance = nullptr;

  uint32_t m_decalSortOrderCounter = 0;  // monotonically incrementing value indicating the draw call order of this decal on the frame

  // Controls active portal space for which virtual view model or player model instances have been generated for.
  // Negative values mean there is no portal that's close enough to the camera.
  int m_virtualInstancePortalIndex = 0;    

  // Persistent renderer-created instances that survive across frames.
  // Maps reference instance → derived instance.  Avoids create/destroy
  // churn that would needlessly bump m_sceneGeneration every frame.
  std::unordered_map<RtInstance*, RtInstance*> m_persistentViewModelInstances;
  std::unordered_map<RtInstance*, RtInstance*> m_persistentVirtualViewModelInstances;
  std::unordered_map<RtInstance*, RtInstance*> m_persistentPlayerModelClones;

  // Removes persistent entries whose references are no longer active and
  // marks the associated derived instances for GC.
  void cleanupPersistentMap(std::unordered_map<RtInstance*, RtInstance*>& map,
                            const std::unordered_set<RtInstance*>& activeReferences);

  // Removes any persistent map entry (key or value) that references a
  // dying instance.  Called from garbageCollection() before the instance
  // is deleted to prevent dangling pointers.
  void erasePersistentMapEntries(RtInstance* dying);

#ifndef NDEBUG
  std::deque<void*> m_destroyedInstanceQuarantine;

  void releaseDestroyedInstanceQuarantine();
#endif
  void destroyInstanceAllocation(RtInstance* instance);

  std::vector<InstanceEventHandler> m_eventHandlers;
  std::vector<uint8_t> m_gcMarkedScratch; // rtx.parallelScenePrepScans

  // Handles the case of when two (or more) identical geometries+textures draw calls have been submitted in a single frame (typically used for two-pass rendering in FF)
  void mergeInstanceHeuristics(RtInstance& instanceToModify, const SceneDraw& drawCall, const MaterialData& materialData, const RtSurface::AlphaState& alphaState) const;

  void registerViewModelCandidate(RtInstance& instance);

  // Adds an instance to the per-frame player-model worklist consumed by
  // filterPlayerModelInstances() / createPlayerModelVirtualInstances().
  // Mirrors registerViewModelCandidate's lazy-clear pattern.
  void registerPlayerModelInstance(RtInstance& instance);

  RtInstance* addInstance(BlasEntry& blas);

  void updateInstance(
      RtInstance& currentInstance, const CameraManager& cameraManager,
      const BlasEntry& blas, const SceneDraw& drawCall, const MaterialData* materialData,
      const RtSurface::AlphaState* alphaOverride = nullptr, const LegacySurfaceDesc* legacyOverride = nullptr);

  void removeInstance(RtInstance* instance);

  static RtSurface::AlphaState calculateAlphaState(const SceneDraw& drawCall, const MaterialData& materialData);

  // Modifies an instance given active developer options. Returns true if the instance was modified
  bool applyDeveloperOptions(RtInstance& currentInstance, const SceneDraw& drawCall);

  void createBillboards(RtInstance& instance, const Vector3& cameraViewDirection);
  // The body of refreshBillboardsForCurrentFrame before the secondary-rays-only step.
  void refreshBillboardsAndBeams(RtInstance& currentInstance, CameraType::Enum cameraType, const Vector3& cameraViewDirection);
  // REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY: clears the camera-ray mask bits of a flagged instance after
  // the billboard step, or hides it when the options cannot keep camera rays away from it (secondary_rays).
  void applySecondaryRaysOnly(RtInstance& instance, CameraType::Enum cameraType);

  void createBeams(RtInstance& instance);

  // Returns the TLAS mask to use for an intersection primitive (billboard / beam) generated
  // from `instance`. Pure function of the instance's alphaState + m_isPlayerModel.
  static uint32_t computeBillboardIntersectionPrimitiveMask(const RtInstance& instance);

  void filterPlayerModelInstances(const Vector3& playerModelPosition, const RtInstance* bodyInstance);

  void detectIfPlayerModelIsVirtual(
    const CameraManager& cameraManager,
    const RayPortalManager& rayPortalManager,
    const Vector3& playerModelPosition,
    bool* out_PlayerModelIsVirtual,
    const struct SingleRayPortalDirectionInfo** out_NearPortalInfo,
    const struct SingleRayPortalDirectionInfo** out_FarPortalInfo) const;
};

}  // namespace dxvk
