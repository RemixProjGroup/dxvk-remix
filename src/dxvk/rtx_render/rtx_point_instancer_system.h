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

#include <memory>
#include <optional>
#include <vector>

#include "../dxvk_format.h"
#include "../dxvk_include.h"

#include "rtx_point_instancer_distances.h"
#include "rtx_resources.h"
#include "rtx_slot_ranges.h"
#include "rtx/pass/instance_culling/point_instancer_culling_binding_indices.h"

namespace dxvk {
  class RtxContext;
  class DxvkContext;
  class InstanceManager;

  /**
    * GPU-driven radius culling system for USD PointInstancer replacements.
    *
    * PointInstancers produce large numbers of identical mesh instances (e.g. foliage,
    * ground clutter) specified by per-instance transforms. This system performs
    * camera-proximity culling entirely on the GPU to limit the number of instances
    * that are visible in the TLAS, reducing BVH traversal cost.
    *
    * Per-frame flow:
    *  1. AccelManager::mergeInstancesIntoBlas pushes N placeholder entries
    *     (mask=0) for each PointInstancer into m_mergedInstances/m_vkInstanceBuffer,
    *     and records batch descriptors for the GPU work.
    *  2. AccelManager::prepareSceneData uploads those placeholders to the GPU.
    *  3. AccelManager::dispatchPointInstancerCulling calls this system's
    *     dispatchCulling() method: a GPU compute shader evaluates each transform
    *     against the camera, and overwrites visible placeholders with full
    *     VkAccelerationStructureInstanceKHR entries (proper transform + mask).
    *     Culled entries stay mask=0 and are skipped by RT hardware.
    *  4. AccelManager::buildTlas proceeds normally.
    *
    * No CPU-side transform iteration occurs.
    */

  /**
    * Describes one PointInstancer dispatch recorded during mergeInstancesIntoBlas.
    * Consumed by dispatchCulling() to drive the GPU compute.
    */
  struct PointInstancerBatch {
    std::shared_ptr<const std::vector<Matrix4>> transforms; // Source instanceToObject transforms (CPU data, uploaded per batch)
    Matrix4 objectToWorld;                         // Object-to-world for this instancer
    Matrix4 prevObjectToWorld;                     // Previous-frame object-to-world (for motion vectors in surface data)
    uint32_t instanceCount;                        // Number of input transforms
    uint32_t baseSurfaceIndex;                     // surfaceIndexOfFirstInstance
    uint32_t surfaceRun;                           // The instancer's run in AccelManager's surface table
    uint32_t customIndexFlags;                     // Upper bits of instanceCustomIndex (no surface mask)
    uint32_t instanceMask;                         // 8-bit visibility mask
    uint32_t sbtOffsetAndFlags;                    // Packed SBT offset (24) | flags (8)
    uint64_t blasReference;                        // BLAS device address
    uint32_t firstIndexInType;                     // Index of first placeholder within its TLAS type array
    uint32_t tlasType;                             // Tlas::Type (Opaque, Unordered, SSS)
    uint32_t instanceBufferByteOffset;             // Absolute byte offset in m_vkInstanceBuffer (resolved before dispatch)
    bool fromHost;                                 // Host (Remix API) instancing rather than a USD PointInstancer
    PointInstancerDistances distances;             // The instancer's own distances
    std::optional<PointInstancerWind> wind;        // rtx.windDeform.instanceShear: leans each placement
  };

  class RtxPointInstancerSystem : public CommonDeviceObject {
  public:
    explicit RtxPointInstancerSystem(DxvkDevice* device);
    ~RtxPointInstancerSystem() = default;

    /**
      * Dispatches the GPU culling compute shader for all recorded batches.
      * Each batch writes VkAccelerationStructureInstanceKHR entries directly
      * into the TLAS instance buffer.
      *
      * \param ctx           Render context.
      * \param instanceBuffer The TLAS instance buffer (m_vkInstanceBuffer).
      * \param batches        Batch descriptors from AccelManager.
      * \param cameraPosition World-space camera position for distance test.
      * \param renderOriginSum x + y of the render origin (absolute = render position + origin), for the wind's phase.
      */
    void dispatchCulling(Rc<DxvkContext> ctx,
                         const Rc<DxvkBuffer>& instanceBuffer,
                         const Rc<DxvkBuffer>& surfaceBuffer,
                         const Rc<DxvkBuffer>& surfaceMaterialBuffer,
                         const std::vector<PointInstancerBatch>& batches,
                         const Vector3& cameraPosition,
                         double renderOriginSum);

    /**
      * Displays ImGui settings for the point instancer culling system.
      */
    static void showImguiSettings();

    // -- Accessors for culling parameters (used by AccelManager) --

    static bool isEnabled()   { return enable(); }
    static PointInstancerCulling getCulling(const PointInstancerDistances& own, bool fromHost) {
      return calcPointInstancerCulling(own, fromHost, { enable(), cullHostInstancers(), cullingRadius(), fadeStartRadius() });
    }
    static bool skipsFarInstancers()   { return enable() && skipFarInstancers(); }

  private:
    void selfCheckUploads(uint32_t threadCount);

    // -- RTX Options --------------------------------------------------------

    RTX_OPTION("rtx.pointInstancer", bool, enable, true,
      "Enables radius-based culling for USD PointInstancer replacements. "
      "When disabled, all instances are submitted to the TLAS regardless of distance.");

    static void onCullingRadiusChanged(DxvkDevice*) {
      // Ensure fadeStartRadius stays below cullingRadius
      fadeStartRadiusObject().setMaxValue(cullingRadius());
    }

    static void onFadeStartRadiusChanged(DxvkDevice*) {
      // Ensure cullingRadius stays above fadeStartRadius
      cullingRadiusObject().setMinValue(fadeStartRadius());
    }

    RTX_OPTION_ARGS("rtx.pointInstancer", float, cullingRadius, 5000.f,
      "Maximum distance (in world units) from the camera beyond which "
      "PointInstancer instances are culled. Instances farther than this "
      "distance are not included in the TLAS. "
      "A PointInstancer prim can set its own distance with the attribute remix:cullingRadius, where 0 means that it is never culled.",
      args.minValue = 0.f;
      args.onChangeCallback = onCullingRadiusChanged);

    RTX_OPTION_ARGS("rtx.pointInstancer", float, fadeStartRadius, 0.f,
      "Distance (in world units) from the camera at which instances begin "
      "to be stochastically removed to create a smooth density falloff. "
      "Set to 0 to disable the fade region (hard culling boundary only). "
      "Must be less than cullingRadius. "
      "A PointInstancer prim can set its own distance with the attribute remix:fadeStartRadius.",
      args.minValue = 0.f;
      args.onChangeCallback = onFadeStartRadiusChanged);

    RTX_OPTION("rtx.pointInstancer", bool, cullHostInstancers, false,
      "Applies the distance culling above to instancing from the host through the Remix API (GPU-instanced draws) too, "
      "not only to USD PointInstancer replacements. A PointInstancer replacement that sets its own remix:cullingRadius follows it "
      "in either case. Culled instances disappear from the primary view, reflections and "
      "shadows alike, and the TLAS time saved is small.");

    RTX_OPTION("rtx.pointInstancer", bool, skipFarInstancers, true,
      "Leaves a PointInstancer out of the scene while all of its instances are farther away than cullingRadius, instead of "
      "culling them one by one. It saves GPU time and memory in large scenes, and leaves more room below the limit of about "
      "two million surfaces per frame. The picture is the same.");

    RTX_OPTION("rtx.pointInstancer", bool, singleDispatch, true,
      "Culls all PointInstancer batches of a frame with one compute dispatch over a shared transform buffer and batch "
      "table, instead of one dispatch per batch. The output is the same.");

    RTX_OPTION("rtx.pointInstancer", bool, skipUnchangedUploads, true,
      "Uploads only the PointInstancer transforms and batches that differ from the previous frame's. "
      "The output is the same.");

    // -- GPU resources ------------------------------------------------------

    Rc<DxvkBuffer> m_cb;            // Per-dispatch constant buffer
    Rc<DxvkBuffer> m_transformsGpu; // All batches' input transforms, concatenated
    Rc<DxvkBuffer> m_batchesGpu;    // PointInstancerCullingBatch table
    Rc<DxvkBuffer> m_threadBatchGpu;// Global thread index -> batch index
    Rc<DxvkBuffer> m_windGpu;       // PointInstancerWind per batch (rtx.windDeform.instanceShear)

    // -- Upload cache (rtx.pointInstancer.skipUnchangedUploads) ---------------

    // The placements: transforms of every batch, one after another. The host hands the runtime a new
    // transform array (new shared_ptr) per draw per frame even when nothing moved, so those are compared by value.
    slot_ranges::SharedListTable<Matrix4> m_transforms;
    // Global thread index -> batch index.
    slot_ranges::SlotValueTable m_threadBatches { 0 };
    std::vector<PointInstancerCullingBatch> m_uploadedBatches;

    // Scratch, reused per frame
    std::vector<PointInstancerCullingBatch> m_batchScratch;
    std::vector<PointInstancerWind> m_windScratch;
    uint32_t m_uploadCheckMismatches = 0;
  };
}
