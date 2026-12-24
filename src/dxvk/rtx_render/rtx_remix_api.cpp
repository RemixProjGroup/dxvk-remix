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

#define RTX_REMIX_PNEXT_CHECK_STRUCTS

#include "rtx_asset_data_manager.h"
#include "rtx_asset_replacer.h"
#include "rtx_light_manager.h"
#include "rtx_lights.h"
#include "rtx_objectpicking.h"
#include "rtx_option.h"
#include "rtx_globals.h"
#include "rtx_options.h"
#include "rtx_debug_view.h"
#include "rtx_external_effects.h"
#include "rtx_fork_game_state.h"

#include "../dxvk_device.h"
#include "../dxvk_objects.h"
#include "../imgui/dxvk_imgui.h"
#include "rtx_context.h"
#include "rtx_fork_camera_origin.h"
#include "../dxvk_perf_counters.h"
#include "rtx_texture_manager.h"
#include "rtx_vram_budget.h"
#include "rtx_geometry_utils.h"
#include "rtx_mesh_refresh.h"
#include "rtx_raster_particles.h"

#include <remix/remix_c.h>
#include "rtx_remix_pnext.h"
#include "rtx_remix_api_device.h"
#include "rtx_remix_api_light.h"
#include "rtx_remix_api_material.h"
#include "rtx_host_settings.h"

#include "../dxvk_image.h"
#include "../dxvk_util.h"

#include "../../util/util_math.h"
#include "../../util/util_remix_api_asset_name.h"
#include "../../util/util_remix_api_discovery.h"
#include "../../util/util_remix_api_guard.h"
#include "../../util/util_remix_api_version.h"
#include "../../util/util_rollback.h"
#include "../../util/util_vector.h"
#include "../../util/util_string.h"
#include "../../util/util_sentry.h"

#include "rtx_option_layer.h"
#include "../../util/util_hash_set_layer.h"
#include "../../util/xxHash/xxhash.h"

#include "rtx_fork_hooks.h"
#include "rtx_allocation_trace.h"
#include "rtx_frontend_interface.h"
#include "rtx_fork_api_recorder.h"
#include "rtx_retained_scene.h"
#include "rtx_material_update.h"
#include "rtx_option_manager.h"
#include "rtx/pass/screen_overlay/screen_overlay.h"  // SCREEN_OVERLAY_FLAG_*
#include "rtx/pass/interleave_geometry_indices.h"    // INTERLEAVE_DECODE_*

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace dxvk {
  extern bool g_allowSrgbConversionForOutput;
  extern bool g_forceKeepObjectPickingImage;
  extern bool g_remixApiEditorModeEnabled;   // defined in rtx_scene_manager.cpp

  extern std::array<uint8_t, 3> g_customHighlightColor;
}

namespace {
  // Where host texture imports went, reported every 256 imports so a log shows how
  // much texture memory sharing and the mip cap are saving. "Not duplicated"
  // is the game image's size: what a copy would have cost.
  struct HostImportStats {
    std::atomic<uint64_t> imports { 0 };
    std::atomic<uint64_t> shared { 0 };
    std::atomic<uint64_t> sharedBytes { 0 };
    std::atomic<uint64_t> copied { 0 };
    std::atomic<uint64_t> copiedBytes { 0 };
    std::atomic<uint64_t> capped { 0 };
    std::atomic<uint64_t> cappedSkippedBytes { 0 };
    std::atomic<uint64_t> copiedOnWrite { 0 };
    std::atomic<uint64_t> copiedOnWriteBytes { 0 };
    // remixapi_ReplaceD3D11TextureEx (and an import under a live hash): the
    // entry was re-pointed at a new image in place / the handle was gone by
    // the time the replace reached the render thread.
    std::atomic<uint64_t> replaced { 0 };
    std::atomic<uint64_t> replaceDropped { 0 };

    void note(bool isShared, uint64_t bytes, uint64_t skippedBytes) {
      (isShared ? shared : copied) += 1;
      (isShared ? sharedBytes : copiedBytes) += bytes;
      if (skippedBytes > 0) {
        capped += 1;
        cappedSkippedBytes += skippedBytes;
      }
      if ((++imports % 256) == 0) {
        dxvk::Logger::info(dxvk::str::format(
          "[HostImport] ", imports.load(), " imports: shared ", shared.load(), " (",
          sharedBytes.load() >> 20, " MiB not duplicated), copied ", copied.load(), " (",
          copiedBytes.load() >> 20, " MiB), mip cap applied to ", capped.load(), " (",
          cappedSkippedBytes.load() >> 20, " MiB of top mips skipped), copied on write ",
          copiedOnWrite.load(), " (", copiedOnWriteBytes.load() >> 20, " MiB), replaced in place ",
          replaced.load(), " (", replaceDropped.load(), " dropped: handle gone)"));
      }
    }
  };
  HostImportStats s_hostImportStats;

  // DEFAULT-usage images Remix samples in place (rtx.hostImport.shareDefaultTextures),
  // with the texture hashes registered on each. CS thread only: filled by the
  // import's CS command, drained by remixHostImportCopyOnWrite.
  std::unordered_map<const dxvk::DxvkImage*, std::vector<uint64_t>> s_sharedDefaultImports;
  // Every image registered by an import, with its texture hashes. CS thread only, filled by
  // registerImportedView and drained when the game destroys the texture (remixHostImportDetachReleased).
  std::unordered_map<const dxvk::DxvkImage*, std::vector<uint64_t>> s_importedImageHashes;
  uint64_t s_apiVersion{ 0 };
  // Chained structs that the API functions skipped (remixapi_TakeIgnoredStructs).
  remixapi_discovery::IgnoredStructLog s_ignoredStructs;
  std::unique_ptr<dxvk::RemixApiDevice> s_dxvkDevice;
  // Lock order invariant:
  //   s_mutex is taken BEFORE the host device lock (RemixApiDevice::LockDevice). Every emit takes the device lock,
  //   and a D3D9 Present runs remixapi_AutoInstancePersistentLights without it. CS lambdas take neither lock.
  //   s_mutex is taken BEFORE dxvk::RtxOptionImpl::getUpdateMutex().
  // Any code path that needs both must respect this order. RtxOption mutators
  // (setValue / addHash / clearHash / removeHash and friends) internally
  // acquire the RtxOption update mutex, so callers that already hold s_mutex
  // (e.g. mutateTextureHashOption via remixapi_AddTextureHash /
  // remixapi_RemoveTextureHash) must not invert this order. Conversely, any
  // lambda enqueued via EmitCs that runs under the RtxOption update mutex
  // must not re-enter s_mutex.
  dxvk::mutex s_mutex {};

  // The frame-boundary callback state lives in rtx_fork_api_entry.cpp. Access it through fork_hooks:
  //   notifyBeginScene()        — DrawInstance / DrawLightInstance call sites
  //   registerCallbacks()       — remixapi_RegisterCallbacks body
  //   shutdownCallbacks()       — remixapi_Shutdown
  //   presentCallbackDispatch() — remixapi_Present after native Present call

  // Global pending queues; applied to the device at safe points (frame/present)
  struct PendingLightUpdate { remixapi_LightHandle handle; std::optional<dxvk::RtLight> rtLight; };
  struct PendingDomeUpdate {
    remixapi_LightHandle handle;
    dxvk::Matrix4        transform;
    std::filesystem::path texturePath;
    dxvk::Vector3        radiance;
  };
  struct PendingLightCreate {
    remixapi_LightHandle handle;
    std::optional<dxvk::RtLight> rtLight;
    bool isDome;
    dxvk::Vector3 radiance;
    dxvk::Matrix4 transform;
    std::filesystem::path texturePath;
  };
  // Owned copy of a mesh surface buffered by remixapi_CreateMeshBatched
  // so the source pointers can safely go out of scope before the render
  // thread consumes them.
  struct OwnedSurface {
    std::vector<remixapi_HardcodedVertex> vertices;
    std::vector<uint32_t> indices;
    bool hasSkinning;
    uint32_t bonesPerVertex;
    std::vector<float> blendWeights;
    std::vector<uint32_t> blendIndices;
    remixapi_MaterialHandle material;
    // The vertices' padding holds a second texture coordinate set (writeSecondaryTexcoords).
    bool hasSecondaryTexcoords = false;
  };
  struct PendingMeshCreate {
    remixapi_MeshHandle handle;
    uint64_t hash;
    std::vector<OwnedSurface> surfaces;
  };
  std::vector<PendingLightCreate> s_pendingLightCreates;
  std::vector<PendingLightUpdate> s_pendingLightUpdates;
  std::vector<PendingDomeUpdate>  s_pendingDomeUpdates;
  // Holds a light until the frame ends or until it is created again.
  std::unordered_set<remixapi_LightHandle> s_pendingLightDestroys;
  std::vector<PendingMeshCreate>    s_pendingMeshCreates;
  // True while s_pendingMeshCreates may be non-empty. Written under s_mutex, read without it
  // by DrawInstance so an idle frame does not take s_mutex twice per draw.
  std::atomic<bool> s_hasPendingMeshCreates { false };
  // Mesh handles created through the API and not destroyed yet, guarded by s_mutex. Mirrors
  // AssetReplacer::m_extMeshes (the CS applies creates and destroys in the order they were
  // queued), so a repeated create of a live handle, which the CS would drop, can be dropped
  // before the host thread pays for buffers and copies.
  std::unordered_set<remixapi_MeshHandle> s_liveMeshHandles;
  // rtx.hostImport.refreshGeometryInPlace: the host-visible vertex and index buffers of the last refresh of each
  // surface of a mesh (by source surface index), guarded by s_mutex. A refresh with the same sizes writes into a fresh
  // physical slice of these buffers (DxvkBuffer::allocSlice, which hands out only slices no GPU work still reads) and
  // the command stream makes that slice current (DxvkContext::invalidateBuffer) in order with the frame's other work,
  // the way D3D9 discards a dynamic buffer. Freed by DestroyMesh and on device registration.
  struct RefreshSlot {
    dxvk::Rc<dxvk::DxvkBuffer> vertexBuffer;
    dxvk::Rc<dxvk::DxvkBuffer> indexBuffer;
    size_t vertexBytes = 0;
    size_t indexBytes = 0;
  };
  std::unordered_map<remixapi_MeshHandle, std::vector<RefreshSlot>> s_refreshSlots;
  // [MeshRefresh] counters for the periodic log line: refreshes written in place, refreshes that allocated (first one
  // of a surface or a size change), and the bytes copied by both.
  std::atomic<uint64_t> s_refreshInPlace { 0 };
  std::atomic<uint64_t> s_refreshAllocated { 0 };
  std::atomic<uint64_t> s_refreshBytes { 0 };
  // A buffer named by remixapi_CreateBufferFromData, remixapi_ImportD3D11Buffer, remixapi_ImportD3D9Buffer or
  // remixapi_CreateHostBuffer.
  struct ApiBuffer {
    dxvk::Rc<dxvk::DxvkBuffer> buffer;
    VkDeviceSize size = 0;
    // The memory remixapi_CreateHostBuffer hands the host. BufferWritten copies its ranges into buffer.
    std::unique_ptr<uint8_t[]> hostMemory;
    // remixapi_CreateBufferFromData: buffer is host-visible and holds the host's data, so the CPU can read it.
    bool cpuReadable = false;
    // remixapi_ImportD3D9Buffer: the D3D9 buffer, whose pending writes are uploaded before each call that reads it.
    // Only the calling threads hold it, never the command stream.
    std::shared_ptr<dxvk::RemixApiBufferSource> hostSource;
  };
  // The live buffers by caller id, guarded by s_mutex.
  std::unordered_map<uint64_t, ApiBuffer> s_buffers;
  // The conventions of remixapi_SetSceneConventions, guarded by s_mutex.
  struct SceneConventions {
    bool declared = false;
    uint32_t matrixLayout = REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4;
    VkFrontFace frontFace = VK_FRONT_FACE_CLOCKWISE;
    bool uvBottomLeft = false;
    // The declared world to the runtime's world. Identity without REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD.
    dxvk::Matrix4 worldToRuntime;
  };
  SceneConventions s_conventions;
  // Set by the first CreateMeshFromBuffers or DescribeInstances, after which conventions can no longer be declared.
  // Guarded by s_mutex.
  bool s_vnextContentMade = false;
  // An instance stream (remixapi_InstanceStreamEXT) as DescribeInstances checked it, kept so that UpdateInstances can
  // read it again.
  struct InstanceStream {
    remixapi_BufferRange range {};
    uint32_t stride = 0;
    uint32_t count = 0;
    uint32_t layout = REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX;
    uint32_t matrixOffset = 0;
    uint32_t positionOffset = 0;
    uint32_t rotationOffset = REMIXAPI_INSTANCE_STREAM_NO_FIELD;
    uint32_t scaleOffset = REMIXAPI_INSTANCE_STREAM_NO_FIELD;
    // The declared matrix layout of the elements of a MATRIX stream.
    uint32_t matrixLayout = REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4;
  };
  // An instance of remixapi_DescribeInstances (docs/RemixApi.md, "Instances by id").
  struct VNextInstance {
    // The retained scene's handle. Another engine object under the same id gets a new handle.
    uint64_t handle = 0;
    bool identified = false;
    uint64_t engineObject = 0;
    uint32_t generation = 0;
    bool visible = true;
    // The description the scene was last given. An update the scene cannot apply in place changes it and describes
    // it again.
    dxvk::frontend::SceneInstanceDesc desc;
    std::optional<InstanceStream> stream;
  };
  // The live instances of remixapi_DescribeInstances by caller id, guarded by s_mutex.
  std::unordered_map<uint64_t, VNextInstance> s_vnextInstances;
  // A mesh of remixapi_CreateMeshFromBuffers, defined with the code that builds it.
  struct BufferMesh;
  // The live meshes made with REMIXAPI_MESH_FLAG_UPDATABLE or _DEFORMING, guarded by s_mutex. The calling threads read
  // only the parts of a BufferMesh that never change after the create. The command stream owns the rest.
  std::unordered_map<remixapi_MeshHandle, std::shared_ptr<BufferMesh>> s_updatableMeshes;
  // The D3D9 buffers each live updatable mesh reads (ApiBuffer::hostSource), uploaded before each read, guarded by
  // s_mutex. They are kept apart from BufferMesh, which the command stream holds.
  std::unordered_map<remixapi_MeshHandle, std::vector<std::shared_ptr<dxvk::RemixApiBufferSource>>> s_updatableMeshSources;
  // The live meshes made with REMIXAPI_MESH_FLAG_DEFORMING, guarded by s_mutex. The count is read without it, so a
  // frame without deforming meshes does not take s_mutex for them.
  std::unordered_set<remixapi_MeshHandle> s_deformingMeshes;
  std::atomic<uint32_t> s_deformingMeshCount { 0 };
  // Emits the reads of REMIXAPI_MESH_FLAG_DEFORMING meshes for the current frame: the given mesh when it deforms, or
  // with mesh null every deforming mesh. The caller holds s_mutex.
  void emitDeformingReads(dxvk::RemixApiDevice* remixDevice, remixapi_MeshHandle mesh);
  // The bones the vertices of each live skinned mesh name (its highest blend index plus one), guarded by s_mutex.
  // An instance of the mesh that sends fewer bones gets the rest as identity (SkinningDesc::usedBones).
  std::unordered_map<remixapi_MeshHandle, uint32_t> s_meshBones;
  // The description summary of each material created through the API and not destroyed yet, guarded by s_mutex.
  std::unordered_map<remixapi_MaterialHandle, dxvk::ApiMaterialSummary> s_liveMaterials;
  // Sticky: set once any external (C-API) light is registered. Used to gate the
  // per-frame persistent-light re-instancing on the native-D3D9 present path so
  // native-only consumers (no C-API lights) skip it entirely. See
  // remixapi_AutoInstancePersistentLights.
  std::atomic<bool> s_externalLightApiUsed { false };


  dxvk::RemixApiDevice* tryAsDxvk() {
    return s_dxvkDevice.get();
  }

  // ---- Input checks (docs/frontend-conformance.md) ------------------------------------------------------------------
  // The checks that need the API's own structs run here. The scene interface checks the rest, so every frontend gets
  // them. Both count into the same [SceneInput] line.

  void countInput(dxvk::SceneInput reason, uint32_t count = 1) {
    if (dxvk::RemixApiDevice* device = tryAsDxvk()) {
      device->GetDXVKDevice()->getCommon()->getSceneManager().sceneInput().add(reason, count);
    }
  }

  void countInput(const dxvk::SceneInputRecord& record) {
    if (dxvk::RemixApiDevice* device = tryAsDxvk()) {
      device->GetDXVKDevice()->getCommon()->getSceneManager().sceneInput().add(record);
    }
  }

  // Returns why a surface cannot be built, or SceneInput::Count when it can.
  dxvk::SceneInput checkSurface(const remixapi_MeshInfoSurfaceTriangles& surface) {
    if (surface.vertices_count == 0) {
      return dxvk::SceneInput::Empty;
    }
    if (surface.vertices_values == nullptr || (surface.indices_count != 0 && surface.indices_values == nullptr)) {
      return dxvk::SceneInput::Data;
    }
    // The geometry holds 32-bit counts.
    if (surface.vertices_count >= UINT32_MAX || surface.indices_count >= UINT32_MAX) {
      return dxvk::SceneInput::Data;
    }
    if (surface.skinning_hasvalue) {
      const remixapi_MeshInfoSkinning& skinning = surface.skinning_value;
      const uint64_t needed = uint64_t(surface.vertices_count) * skinning.bonesPerVertex;
      if (skinning.bonesPerVertex == 0 || skinning.bonesPerVertex > REMIXAPI_INSTANCE_INFO_MAX_BONES_COUNT ||
          skinning.blendIndices_values == nullptr || skinning.blendWeights_values == nullptr ||
          skinning.blendIndices_count < needed || skinning.blendWeights_count < needed) {
        return dxvk::SceneInput::Data;
      }
    }
    return dxvk::SceneInput::Count;
  }

  // Fixes a surface's copied vertices and indices (scene_input::fixTriangles) and counts the fixes.
  // A surface without indices is a list of whole triangles, so one or two vertices past the last whole triangle are
  // part of no triangle. Upstream rejects such a surface; it is built here as before and those vertices are ignored.
  // Warns once per mesh handle, so a host can find the mesh.
  void warnTrailingVertices(remixapi_MeshHandle handle, size_t surfaceIndex, const remixapi_MeshInfoSurfaceTriangles& surface) {
    if (surface.indices_count != 0 || surface.vertices_count % 3 == 0) {
      return;
    }
    static dxvk::mutex s_warnedMutex;
    static std::unordered_set<remixapi_MeshHandle> s_warned;
    {
      std::lock_guard lock { s_warnedMutex };
      if (!s_warned.insert(handle).second) {
        return;
      }
    }
    dxvk::Logger::warn(dxvk::str::format("[RemixApi] Mesh 0x", std::hex, reinterpret_cast<uintptr_t>(handle), std::dec, " surface ",
                             surfaceIndex, " has no indices and ", surface.vertices_count,
                             " vertices, which is not a multiple of 3. Its last ", surface.vertices_count % 3,
                             " vertices are part of no triangle and are ignored."));
  }

  void fixSurface(remixapi_HardcodedVertex* vertices, uint32_t vertexCount, uint32_t* indices, uint32_t indexCount) {
    const dxvk::scene_input::TriangleFix fix = dxvk::scene_input::fixTriangles(
      reinterpret_cast<uint8_t*>(vertices) + offsetof(remixapi_HardcodedVertex, position), sizeof(remixapi_HardcodedVertex),
      vertexCount, indexCount != 0 ? indices : nullptr, indexCount, true);
    if (fix.positions != 0) {
      countInput(dxvk::SceneInput::Position);
    }
    if (fix.indices != 0) {
      countInput(dxvk::SceneInput::Index);
    }
  }

  // The second texture coordinate set rides in the vertex's padding, so the runtime's copy of an interleaved vertex
  // buffer keeps it next to the first set. See documentation/SecondaryTexcoordLayers.md.
  constexpr uint32_t kSecondaryTexcoordOffset = offsetof(remixapi_HardcodedVertex, _pad0);
  static_assert(offsetof(remixapi_HardcodedVertex, _pad1) == kSecondaryTexcoordOffset + sizeof(float));

  // Returns surface surfaceIndex's second texture coordinates from remixapi_MeshInfoSecondaryTexcoordEXT.
  // Returns null when the surface has none or the count does not match its vertices.
  const remixapi_Float2D* findSecondaryTexcoords(const remixapi_MeshInfo& info, size_t surfaceIndex, uint64_t vertexCount) {
    const auto ext = pnext::find<remixapi_MeshInfoSecondaryTexcoordEXT>(&info);
    if (ext == nullptr || ext->surfaces_values == nullptr || surfaceIndex >= ext->surfaces_count) {
      return nullptr;
    }
    const remixapi_MeshInfoSurfaceSecondaryTexcoord& surface = ext->surfaces_values[surfaceIndex];
    if (surface.texcoords_values == nullptr || surface.texcoords_count != vertexCount) {
      return nullptr;
    }
    return surface.texcoords_values;
  }

  // Writes the second texture coordinates into the copied vertices' padding.
  void writeSecondaryTexcoords(remixapi_HardcodedVertex* vertices, uint64_t vertexCount, const remixapi_Float2D* texcoords) {
    for (uint64_t i = 0; i < vertexCount; i++) {
      std::memcpy(reinterpret_cast<uint8_t*>(&vertices[i]) + kSecondaryTexcoordOffset, &texcoords[i], sizeof(remixapi_Float2D));
    }
  }

  // A blend index the backend packs into a byte. A larger one becomes 0.
  uint32_t packableBlendIndex(uint32_t index, bool& fixed) {
    if (index < dxvk::kSceneInputMaxBones) {
      return index;
    }
    fixed = true;
    return 0;
  }

  // The bytes one bone matrix of a REMIXAPI_MATRIX_LAYOUT_* layout takes, or 0 for an unknown layout.
  uint32_t boneMatrixBytes(uint32_t layout) {
    switch (layout) {
    case REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4:
    case REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X3:
      return 12 * sizeof(float);
    case REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X4:
    case REMIXAPI_MATRIX_LAYOUT_COLUMN_MAJOR_4X4:
      return 16 * sizeof(float);
    default:
      return 0;
    }
  }

  // Reads one bone of a remixapi_InstanceInfoBonePaletteEXT as a remixapi_Transform.
  remixapi_Transform readPaletteBone(const uint8_t* bone, uint32_t layout) {
    remixapi_Transform t {};
    float m[16] = {};
    std::memcpy(m, bone, boneMatrixBytes(layout));
    switch (layout) {
    case REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4:
      std::memcpy(&t.matrix[0][0], m, sizeof(t.matrix));
      break;
    case REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X3:
      // Row c of the source holds column c of the transform.
      for (uint32_t r = 0; r < 3; ++r) {
        for (uint32_t c = 0; c < 4; ++c) {
          t.matrix[r][c] = m[c * 3 + r];
        }
      }
      break;
    default:
      // ROW_VECTOR_4X4 and COLUMN_MAJOR_4X4 store column c of the transform in m[c * 4] to m[c * 4 + 3].
      for (uint32_t r = 0; r < 3; ++r) {
        for (uint32_t c = 0; c < 4; ++c) {
          t.matrix[r][c] = m[c * 4 + r];
        }
      }
      break;
    }
    return t;
  }

  // Returns why an instance description cannot be read, or SceneInput::Count when it can.
  // Returns the remixapi_InstanceTintEXT chained from pNext, or null.
  const remixapi_InstanceTintEXT* findInstanceTint(const void* pNext) {
    struct Header { remixapi_StructType sType; void* pNext; };
    uint32_t walked = 0;
    for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
         h = static_cast<const Header*>(h->pNext), ++walked) {
      if (h->sType == REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT) {
        return reinterpret_cast<const remixapi_InstanceTintEXT*>(h);
      }
      if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
        break;
      }
    }
    return nullptr;
  }

  static_assert(sizeof(remixapi_InstanceTintEXT) - offsetof(remixapi_InstanceTintEXT, bodySize) == 24,
                "The body of a flat struct is the same on x86 and x64");

  // Returns the remixapi_InstanceInfoRayVisibilityEXT chained from pNext, or null.
  const remixapi_InstanceInfoRayVisibilityEXT* findInstanceRayVisibility(const void* pNext) {
    struct Header { remixapi_StructType sType; void* pNext; };
    uint32_t walked = 0;
    for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
         h = static_cast<const Header*>(h->pNext), ++walked) {
      if (h->sType == REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT) {
        return reinterpret_cast<const remixapi_InstanceInfoRayVisibilityEXT*>(h);
      }
      if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
        break;
      }
    }
    return nullptr;
  }

  // Returns the remixapi_InstanceInfoWindEXT chained from pNext, or null.
  const remixapi_InstanceInfoWindEXT* findInstanceWind(const void* pNext) {
    struct Header { remixapi_StructType sType; void* pNext; };
    uint32_t walked = 0;
    for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
         h = static_cast<const Header*>(h->pNext), ++walked) {
      if (h->sType == REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT) {
        return reinterpret_cast<const remixapi_InstanceInfoWindEXT*>(h);
      }
      if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
        break;
      }
    }
    return nullptr;
  }

  constexpr uint32_t kRayVisibilityBodyRev1 =
    uint32_t(sizeof(remixapi_InstanceInfoRayVisibilityEXT) - offsetof(remixapi_InstanceInfoRayVisibilityEXT, bodySize));
  static_assert(kRayVisibilityBodyRev1 == 16, "The body of a flat struct is the same on x86 and x64");
  constexpr uint32_t kRayVisibilityKnownFlags = REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY;

  // The body sizes of remixapi_InstanceInfoWindEXT revisions 1 and 2.
  constexpr uint32_t kWindBodyRev1 = uint32_t(offsetof(remixapi_InstanceInfoWindEXT, time) - offsetof(remixapi_InstanceInfoWindEXT, bodySize));
  constexpr uint32_t kWindBodyRev2 = uint32_t(sizeof(remixapi_InstanceInfoWindEXT) - offsetof(remixapi_InstanceInfoWindEXT, bodySize));
  static_assert(kWindBodyRev1 == 64 && kWindBodyRev2 == 104, "The body of a flat struct is the same on x86 and x64");

  // Returns true when the struct carries the revision 2 fields.
  bool windHasRevision2(const remixapi_InstanceInfoWindEXT& w) {
    return w.revision >= 2 && w.bodySize >= kWindBodyRev2;
  }

  bool windFinite(const remixapi_InstanceInfoWindEXT& w) {
    const float* f = &w.amplitude;
    for (int i = 0; i < 10; ++i) {
      if (!std::isfinite(f[i])) {
        return false;
      }
    }
    if (windHasRevision2(w)) {
      const float* f2 = &w.time;
      for (int i = 0; i < 9; ++i) {
        if (!std::isfinite(f2[i])) {
          return false;
        }
      }
    }
    return true;
  }

  // The wind of an instance as the scene keeps it, or none: the option is off, the model is unknown, or the amplitude
  // is 0 (the rest pose, which shares the mesh's geometry).
  std::optional<dxvk::WindDeformState> instanceWind(const remixapi_InstanceInfoWindEXT* ext) {
    if (ext == nullptr || !dxvk::RtxOptions::WindDeform::enable() || ext->model != REMIXAPI_WIND_MODEL_FO4_TREE ||
        !(ext->amplitude > 0.f)) {
      return std::nullopt;
    }
    dxvk::WindDeformState w;
    w.amplitude = std::min(ext->amplitude, 1.f);
    w.leafPhase = ext->leafPhase;
    w.bendPhase = ext->bendPhase;
    w.ampMin = ext->ampMin;
    w.ampHalf = ext->ampHalf;
    w.invHeight = ext->invHeight;
    w.leafScale = ext->leafScale;
    w.direction = dxvk::Vector3(ext->direction[0], ext->direction[1], ext->direction[2]);
    return w;
  }

  // The grass wind of a GPU-instanced draw as the scene keeps it, or none: the option is off, the model is not grass,
  // the struct is older than revision 2, or the weights are all 0.
  std::optional<PointInstancerWind> instanceShearWind(const remixapi_InstanceInfoWindEXT* ext) {
    if (ext == nullptr || !dxvk::RtxOptions::WindDeform::instanceShear() || ext->model != REMIXAPI_WIND_MODEL_FO4_GRASS ||
        !windHasRevision2(*ext)) {
      return std::nullopt;
    }
    if (ext->weight[0] == 0.f && ext->weight[1] == 0.f && ext->weight[2] == 0.f && ext->weight[3] == 0.f) {
      return std::nullopt;
    }
    PointInstancerWind w {};
    w.weight = vec4(ext->weight[0], ext->weight[1], ext->weight[2], ext->weight[3]);
    w.direction = vec3(ext->direction[0], ext->direction[1], ext->direction[2]);
    w.time = ext->time;
    w.timePrev = ext->timePrev;
    w.speed = ext->speed;
    w.ampMin = ext->ampMin;
    w.ampHalf = ext->ampHalf;
    // The render origin's part of the bias is added at the dispatch (RtxPointInstancerSystem::dispatchCulling).
    w.phaseBias = -ext->phaseOffset;
    w.phaseScale = ext->gameScale / 128.f;
    return w;
  }

  // An instance tint as the scene keeps it: clamped to [0, 1], and none for (1, 1, 1, 1).
  std::optional<dxvk::Vector4> instanceTint(const float (&tint)[4]) {
    const dxvk::Vector4 clamped {
      std::clamp(tint[0], 0.f, 1.f), std::clamp(tint[1], 0.f, 1.f), std::clamp(tint[2], 0.f, 1.f), std::clamp(tint[3], 0.f, 1.f)
    };
    if (clamped.x == 1.f && clamped.y == 1.f && clamped.z == 1.f && clamped.w == 1.f) {
      return std::nullopt;
    }
    return clamped;
  }

  bool tintFinite(const float (&tint)[4]) {
    return std::isfinite(tint[0]) && std::isfinite(tint[1]) && std::isfinite(tint[2]) && std::isfinite(tint[3]);
  }

  dxvk::SceneInput checkInstanceInfo(const remixapi_InstanceInfo& info) {
    if (const remixapi_InstanceTintEXT* tint = findInstanceTint(info.pNext)) {
      constexpr uint32_t kBody = uint32_t(sizeof(remixapi_InstanceTintEXT) - offsetof(remixapi_InstanceTintEXT, bodySize));
      if (tint->revision < 1 || tint->bodySize < kBody || !tintFinite(tint->tint)) {
        return dxvk::SceneInput::Data;
      }
    }
    if (const remixapi_InstanceInfoRayVisibilityEXT* rays = findInstanceRayVisibility(info.pNext)) {
      if (rays->revision < 1 || rays->bodySize < kRayVisibilityBodyRev1 || (rays->flags & ~kRayVisibilityKnownFlags) != 0 ||
          rays->reserved != 0) {
        return dxvk::SceneInput::Data;
      }
    }
    if (const remixapi_InstanceInfoWindEXT* wind = findInstanceWind(info.pNext)) {
      if (wind->revision < 1 || wind->bodySize < kWindBodyRev1 || !windFinite(*wind)) {
        return dxvk::SceneInput::Data;
      }
    }
    if (auto bones = pnext::find<remixapi_InstanceInfoBoneTransformsEXT>(&info)) {
      if (bones->boneTransforms_count != 0 && bones->boneTransforms_values == nullptr) {
        return dxvk::SceneInput::Data;
      }
    }
    if (auto instancing = pnext::find<remixapi_InstanceInfoGpuInstancingEXT>(&info)) {
      if (instancing->instanceTransforms_count != 0 && instancing->instanceTransforms_values == nullptr) {
        return dxvk::SceneInput::Data;
      }
    }
    if (auto decalOrder = pnext::find<remixapi_InstanceInfoDecalOrderEXT>(&info)) {
      if (decalOrder->sortOrder > 0xFFu) {
        return dxvk::SceneInput::Data;
      }
    }
    if (auto palette = pnext::find<remixapi_InstanceInfoBonePaletteEXT>(&info)) {
      const uint32_t matrixBytes = boneMatrixBytes(palette->layout);
      if (matrixBytes == 0 || palette->stride < matrixBytes || palette->stride % 4 != 0 ||
          (palette->boneCount != 0 && palette->data == nullptr)) {
        return dxvk::SceneInput::Data;
      }
    }
    return dxvk::SceneInput::Count;
  }

  // The bones the vertices of a skinned mesh name, or 0 when the mesh is not known.
  uint32_t meshBones(remixapi_MeshHandle mesh) {
    std::lock_guard lock { s_mutex };
    const auto found = s_meshBones.find(mesh);
    return found != s_meshBones.end() ? found->second : 0;
  }

  // Whether the mesh was made with REMIXAPI_MESH_FLAG_DEFORMING.
  bool isDeformingMesh(remixapi_MeshHandle mesh) {
    if (s_deformingMeshCount.load(std::memory_order_relaxed) == 0) {
      return false;
    }
    std::lock_guard lock { s_mutex };
    return s_deformingMeshes.count(mesh) != 0;
  }


  // from rtx_mod_usd.cpp
  XXH64_hash_t hack_getNextGeomHash() {
    // Deliberately lock-free. This runs on the CS thread via
    // buildExternalMeshSurfacesFromOwned <- applyPendingMeshCreatesOnCs, and a CS lambda
    // must never take s_mutex: the thread that holds s_mutex may be waiting on the device
    // lock, which is held by a thread waiting on CS progress. Taking it here closes that
    // cycle. An atomic gives the same descending sequence without the edge.
    static std::atomic<uint64_t> s_id { UINT64_MAX };
    const uint64_t id = s_id.fetch_sub(1, std::memory_order_relaxed) - 1;
    return XXH64(&id, sizeof(id), 0);
  }


  template<typename T>
  size_t sizeInBytes(const T* values, size_t count) {
    return sizeof(T) * count;
  }


  bool isHResultAliasedWithRemixErrorCode(HRESULT hr) {
    switch (hr) {
    case REMIXAPI_ERROR_CODE_HRESULT_NO_REQUIRED_GPU_FEATURES:
    case REMIXAPI_ERROR_CODE_HRESULT_DRIVER_VERSION_BELOW_MINIMUM:
    case REMIXAPI_ERROR_CODE_HRESULT_DXVK_INSTANCE_EXTENSION_FAIL:
    case REMIXAPI_ERROR_CODE_HRESULT_VK_CREATE_INSTANCE_FAIL:
    case REMIXAPI_ERROR_CODE_HRESULT_VK_CREATE_DEVICE_FAIL: return true;
    default: return false;
    }
  }


  namespace convert {
    using namespace dxvk;

    std::string tostr(const remixapi_MaterialHandle& h) {
      static_assert(sizeof(h) == sizeof(uint64_t));
      return std::to_string(reinterpret_cast<uint64_t>(h));
    }

    Matrix4 tomat4(const remixapi_Transform& transform) {
      const auto& m = transform.matrix;
      return Matrix4 {
        m[0][0], m[1][0], m[2][0], 0.f,
        m[0][1], m[1][1], m[2][1], 0.f,
        m[0][2], m[1][2], m[2][2], 0.f,
        m[0][3], m[1][3], m[2][3], 1.f
      };
    }

    Vector2 tovec2(const remixapi_Float2D& v) {
      return Vector2{ v.x, v.y };
    }

    Vector3 tovec3(const remixapi_Float3D& v) {
      return Vector3 { v.x, v.y, v.z };
    }

    Vector3d tovec3d(const remixapi_Float3D& v) {
      return Vector3d{ v.x, v.y, v.z };
    }

    std::vector<float> toAnimatedFloat1D(const remixapi_AnimatedFloat1D& animated) {
      std::vector<float> result;
      if (animated.pData && animated.numberElements > 0) {
        result.reserve(animated.numberElements);
        for (uint32_t i = 0; i < animated.numberElements; ++i) {
          result.push_back(animated.pData[i]);
        }
      }
      return result;
    }

    std::vector<vec2> toAnimatedFloat2D(const remixapi_AnimatedFloat2D& animated) {
      std::vector<vec2> result;
      if (animated.pData && animated.numberElements > 0) {
        result.reserve(animated.numberElements);
        for (uint32_t i = 0; i < animated.numberElements; ++i) {
          result.push_back(vec2(animated.pData[i].x, animated.pData[i].y));
        }
      }
      return result;
    }

    std::vector<vec3> toAnimatedFloat3D(const remixapi_AnimatedFloat3D& animated) {
      std::vector<vec3> result;
      if (animated.pData && animated.numberElements > 0) {
        result.reserve(animated.numberElements);
        for (uint32_t i = 0; i < animated.numberElements; ++i) {
          result.push_back(vec3(animated.pData[i].x, animated.pData[i].y, animated.pData[i].z));
        }
      }
      return result;
    }

    std::vector<vec4> toAnimatedFloat4D(const remixapi_AnimatedFloat4D& animated) {
      std::vector<vec4> result;
      if (animated.pData && animated.numberElements > 0) {
        result.reserve(animated.numberElements);
        for (uint32_t i = 0; i < animated.numberElements; ++i) {
          result.push_back(vec4(animated.pData[i].x, animated.pData[i].y, animated.pData[i].z, animated.pData[i].w));
        }
      }
      return result;
    }

    constexpr bool tobool(remixapi_Bool b) {
      return !!b;
    }

    std::filesystem::path topath(remixapi_Path p) {
      if (!p) {
        return {};
      }
      return p;
    }

    // --

    struct PreloadSource {
      std::filesystem::path albedoTexture;
      std::filesystem::path normalTexture;
      std::filesystem::path tangentTexture;
      std::filesystem::path emissiveTexture;
      std::filesystem::path transmittanceTexture;
      std::filesystem::path roughnessTexture;
      std::filesystem::path metallicTexture;
      std::filesystem::path heightTexture;
      std::filesystem::path subsurfaceTransmittanceTexture;
      std::filesystem::path subsurfaceThicknessTexture;
      std::filesystem::path subsurfaceSingleScatteringAlbedoTexture;
      std::filesystem::path subsurfaceRadiusTexture;
      std::filesystem::path detailNormalTexture;
      std::filesystem::path layerMaskTexture;
      // The coat-weight texture of remixapi_MaterialInfoOpenPbrEXT, by hash; empty without one.
      std::filesystem::path coatWeightTexture;
      // The specular-occlusion texture of remixapi_MaterialInfoSpecularOcclusionEXT (revision 2), by hash; empty without one.
      std::filesystem::path specularOcclusionTexture;
    };

    // The "0x<hex>" pseudo-path of an API texture (remixapi_CreateTexture), which the preload resolves by image hash.
    std::filesystem::path textureHashPath(uint64_t hash) {
      char text[32];
      std::snprintf(text, sizeof(text), "0x%016llx", static_cast<unsigned long long>(hash));
      return std::filesystem::path(text);
    }

    PreloadSource makePreloadSource(const remixapi_MaterialInfo& info) {
      // TODO: C++20 designated initializers
      if (auto extOpaque = pnext::find<remixapi_MaterialInfoOpaqueEXT>(&info)) {
        auto extSubsurface = pnext::find<remixapi_MaterialInfoOpaqueSubsurfaceEXT>(&info);
        auto extDetailLayers = pnext::find<remixapi_MaterialInfoOpaqueDetailLayersEXT>(&info);
        PreloadSource preload {
          topath(info.albedoTexture),   // albedoTexture;
          topath(info.normalTexture),   // normalTexture;
          topath(info.tangentTexture),  // tangentTexture;
          topath(info.emissiveTexture), // emissiveTexture;
          {},                           // transmittanceTexture;
          topath(extOpaque->roughnessTexture),  // roughnessTexture;
          topath(extOpaque->metallicTexture),   // metallicTexture;
          topath(extOpaque->heightTexture),     // heightTexture;
          topath(extSubsurface ? extSubsurface->subsurfaceTransmittanceTexture          : nullptr), // subsurfaceTransmittanceTexture;
          topath(extSubsurface ? extSubsurface->subsurfaceThicknessTexture              : nullptr), // subsurfaceThicknessTexture;
          topath(extSubsurface ? extSubsurface->subsurfaceSingleScatteringAlbedoTexture : nullptr), // subsurfaceSingleScatteringAlbedoTexture;
          topath(s_apiVersion >= REMIXAPI_VERSION_MAKE(0, 5, 1) && extSubsurface ? extSubsurface->subsurfaceRadiusTexture : nullptr), // subsurfaceRadiusTexture;
          topath(extDetailLayers ? extDetailLayers->detailNormalTexture : nullptr), // detailNormalTexture;
          topath(extDetailLayers ? extDetailLayers->layerMaskTexture    : nullptr), // layerMaskTexture;
        };
        const remixapi_MaterialInfoOpenPbrEXT* openPbr = dxvk::remix_material::findOpenPbr(info.pNext);
        if (openPbr != nullptr && (openPbr->flags & REMIXAPI_OPEN_PBR_FLAG_COAT) != 0 && openPbr->coatWeightTexture != 0) {
          preload.coatWeightTexture = textureHashPath(openPbr->coatWeightTexture);
        }
        const remixapi_MaterialInfoSpecularOcclusionEXT* specOcc = dxvk::remix_material::findSpecularOcclusion(info.pNext);
        if (const uint64_t occTexHash = dxvk::remix_material::getSpecularOcclusionTextureHash(specOcc); occTexHash != 0) {
          preload.specularOcclusionTexture = textureHashPath(occTexHash);
        }
        return preload;
      }
      if (auto extTranslucent = pnext::find<remixapi_MaterialInfoTranslucentEXT>(&info)) {
        return PreloadSource {
          topath(info.albedoTexture),   // albedoTexture;
          topath(info.normalTexture),   // normalTexture;
          topath(info.tangentTexture),  // tangentTexture;
          topath(info.emissiveTexture), // emissiveTexture;
          topath(extTranslucent->transmittanceTexture), // transmittanceTexture;
          {}, // roughnessTexture;
          {}, // metallicTexture;
          {}, // heightTexture;
          {}, // subsurfaceTransmittanceTexture;
          {}, // subsurfaceThicknessTexture;
          {}, // subsurfaceSingleScatteringAlbedoTexture;
          {}, // subsurfaceRadiusTexture;
        };
      }
      if (auto extPortal = pnext::find<remixapi_MaterialInfoPortalEXT>(&info)) {
        return PreloadSource {
          topath(info.albedoTexture),   // albedoTexture;
          topath(info.normalTexture),   // normalTexture;
          topath(info.tangentTexture),  // tangentTexture;
          topath(info.emissiveTexture), // emissiveTexture;
          {}, // transmittanceTexture;
          {}, // roughnessTexture;
          {}, // metallicTexture;
          {}, // heightTexture;
          {}, // subsurfaceTransmittanceTexture;
          {}, // subsurfaceThicknessTexture;
          {}, // subsurfaceSingleScatteringAlbedoTexture;
          {}, // subsurfaceRadiusTexture;
        };
      }
      return {};
    }

    // The textures of a material description (remixapi_MaterialInfoMappingEXT) replace the material's own fields.
    // The material names them by hash, as it names any API texture.
    void applyMapping(PreloadSource& preload, const remix_material::Plan& plan) {
      const auto hashPath = [](uint64_t hash) {
        char text[32];
        std::snprintf(text, sizeof(text), "0x%016llx", static_cast<unsigned long long>(hash));
        return std::filesystem::path(text);
      };
      std::filesystem::path* const fields[remix_material::kOutputCount] = {
        &preload.albedoTexture, &preload.normalTexture, &preload.roughnessTexture, &preload.metallicTexture,
        &preload.emissiveTexture, &preload.heightTexture,
      };
      for (uint32_t output = 0; output < remix_material::kOutputCount; ++output) {
        if (plan.textures[output] != 0) {
          *fields[output] = hashPath(plan.textures[output]);
        }
      }
    }

    MaterialData toRtMaterialFinalized(dxvk::DxvkContext& ctx, const MaterialData& materialWithoutPreload, const PreloadSource& preload) {
      auto preloadTexture = [&ctx](const std::filesystem::path& path)->TextureRef {
        if (path.empty()) {
          return {};
        }

        // "0x<hex>" pseudo-paths refer to API-uploaded textures (remixapi_CreateTexture) by image hash.
        TextureRef hashRef;
        if (dxvk::fork_hooks::textureHashPathLookup(ctx, path, hashRef)) {
          return hashRef;
        }

        auto assetData = AssetDataManager::get().findAsset(path.string());
        if (assetData == nullptr) {
          return {};
        }
        auto uploadedTexture = ctx.getCommonObjects()->getTextureManager()
          .preloadTextureAsset(assetData, dxvk::ColorSpace::AUTO, false);
        return TextureRef { uploadedTexture };
      };

      switch (materialWithoutPreload.getType()) {
      case MaterialDataType::Opaque:
      {
        const auto& src = materialWithoutPreload.getOpaqueMaterialData();
        OpaqueMaterialData opaque {
          preloadTexture(preload.albedoTexture),
          preloadTexture(preload.normalTexture),
          preloadTexture(preload.tangentTexture),
          preloadTexture(preload.heightTexture),
          preloadTexture(preload.roughnessTexture),
          preloadTexture(preload.metallicTexture),
          preloadTexture(preload.emissiveTexture),
          preloadTexture(preload.subsurfaceTransmittanceTexture),
          preloadTexture(preload.subsurfaceThicknessTexture),
          preloadTexture(preload.subsurfaceSingleScatteringAlbedoTexture),
          preloadTexture(preload.subsurfaceRadiusTexture),
          TextureRef(),
          preloadTexture(preload.coatWeightTexture),
          preloadTexture(preload.specularOcclusionTexture),
          src.getAnisotropyConstant(),
          src.getEmissiveIntensity(),
          src.getAlbedoConstant(),
          src.getOpacityConstant(),
          src.getRoughnessConstant(),
          src.getMetallicConstant(),
          src.getEmissiveColorConstant(),
          src.getEnableEmission(),
          src.getEnableEmissionAnimatedOnly(),
          src.getSkyLitParticle(), // Sky-lit particle flag rides through preload
          src.getSpriteSheetRows(),
          src.getSpriteSheetCols(),
          src.getSpriteSheetFPS(),
          src.getEnableThinFilm(),
          src.getAlphaIsThinFilmThickness(),
          src.getThinFilmThicknessConstant(),
          src.getUseLegacyAlphaState(),
          src.getBlendEnabled(),
          src.getBlendType(),
          src.getInvertedBlend(),
          src.getAlphaTestType(),
          src.getAlphaTestReferenceValue(),
          src.getDisplaceIn(),
          src.getDisplaceOut(),
          src.getSubsurfaceTransmittanceColor(),
          src.getSubsurfaceMeasurementDistance(),
          src.getSubsurfaceSingleScatteringAlbedo(),
          src.getSubsurfaceVolumetricAnisotropy(),
          src.getSubsurfaceDiffusionProfile(),
          src.getSubsurfaceRadius(),
          src.getSubsurfaceRadiusScale(),
          src.getSubsurfaceMaxSampleRadius(),
          src.getFilterMode(),
          src.getWrapModeU(),
          src.getWrapModeV(),
          src.getEnableDLSSControlMask(),
          src.getDLSSControlMaskIntensity(),
          src.getDLSSControlMaskToneStrength(),
          src.getDLSSControlMaskStructuralStrength(),
          src.getRoughnessEncoding(),
          src.getSpecularMetalStrength(),
          src.getSpecularMetalParams(),
          src.getSpecularMetalTint(),
          src.getAlbedoTint(),
          src.getTextureScrollRate(),
          src.getTextureScrollAngle(),
          src.getTextureScale(),
          src.getTextureOffset(),
          src.getTextureRotation(),
          src.getDielectricSpecular(),
          src.getDielectricSpecularDirectOnly(),
          src.getSpecularOcclusionConstant(),
          src.getSpecularOcclusionStrength(),
          src.getBsdfModel(),
          src.getSpecularWeight(),
          src.getSpecularColor(),
          src.getSpecularIor(),
          src.getDiffuseRoughness(),
          src.getCoatColor(),
          src.getCoatIor(),
          src.getCoatDarkening(),
          src.getCoatWeightTextureChannel(),
          src.getCoatRoughnessRampMin(),
          src.getCoatRoughnessRampMax(),
          src.getFuzzWeight(),
          src.getFuzzColor(),
          src.getFuzzRoughness(),
          src.getThinFilmIor()
        };
        if (src.getLayers().isSet()) {
          OpaqueMaterialLayers layers = src.getLayers();
          layers.detailNormalTexture = preloadTexture(preload.detailNormalTexture);
          layers.layerMaskTexture = preloadTexture(preload.layerMaskTexture);
          opaque.setLayers(layers);
        }
        return MaterialData { opaque };
      }
      case MaterialDataType::Translucent:
      {
        const auto& src = materialWithoutPreload.getTranslucentMaterialData();
        return MaterialData { TranslucentMaterialData {
          preloadTexture(preload.normalTexture),
          preloadTexture(preload.transmittanceTexture),
          preloadTexture(preload.emissiveTexture),
          src.getRefractiveIndex(),
          src.getTransmittanceColor(),
          src.getTransmittanceMeasurementDistance(),
          src.getEnableEmission(),
          src.getEnableEmissionAnimatedOnly(),
          src.getEmissiveIntensity(),
          src.getEmissiveColorConstant(),
          src.getSpriteSheetRows(),
          src.getSpriteSheetCols(),
          src.getSpriteSheetFPS(),
          src.getEnableThinWalled(),
          src.getThinWallThickness(),
          src.getEnableDiffuseLayer(),
          src.getFilterMode(),
          src.getWrapModeU(),
          src.getWrapModeV(),
          src.getTextureScrollRate(),
          src.getTextureScrollAngle(),
          src.getTextureScale(),
          src.getTextureOffset(),
          src.getTextureRotation()
        } };
      }
      case MaterialDataType::RayPortal:
      {
        const auto& src = materialWithoutPreload.getRayPortalMaterialData();
        return MaterialData { RayPortalMaterialData {
          preloadTexture(preload.emissiveTexture),
          {}, // unused
          src.getRayPortalIndex(),
          src.getSpriteSheetRows(),
          src.getSpriteSheetCols(),
          src.getSpriteSheetFPS(),
          src.getRotationSpeed(),
          src.getEnableEmission(),
          src.getEmissiveIntensity(),
          src.getFilterMode(),
          src.getWrapModeU(),
          src.getWrapModeV()
        } };
      }
      default: assert(0); return materialWithoutPreload;
      }
    }

    // The layers' values without their textures, which toRtMaterialFinalized loads. Any extension may be null.
    OpaqueMaterialLayers toOpaqueMaterialLayers(const remixapi_MaterialInfoOpaqueDetailLayersEXT* detailLayers,
                                                const remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT* detailLayerWeights,
                                                const remixapi_MaterialInfoOpaqueClearCoatEXT* clearCoat) {
      const auto toScale = [](const remixapi_Float2D& scale) {
        return (scale.x == 0.f && scale.y == 0.f) ? Vector2(1.f) : Vector2(scale.x, scale.y);
      };
      OpaqueMaterialLayers layers;
      if (detailLayers != nullptr) {
        layers.detailNormalStrength = topath(detailLayers->detailNormalTexture).empty() ? 0.f : detailLayers->detailNormalStrength;
        layers.detailNormalTexcoordScale = toScale(detailLayers->detailNormalTexcoordScale);
        layers.layerMaskChannel = detailLayers->layerMaskChannel;
        layers.layerMaskStrength = detailLayers->layerMaskStrength;
        layers.layerAlbedo = tovec3(detailLayers->layerAlbedo);
        layers.layerRoughness = detailLayers->layerRoughness;
        layers.layerMetallic = detailLayers->layerMetallic;
        layers.layerTexcoordScale = toScale(detailLayers->layerTexcoordScale);
        if (detailLayerWeights != nullptr) {
          static_assert(OpaqueMaterialLayers::kVertexWeightDetailNormal == REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_DETAIL_NORMAL);
          static_assert(OpaqueMaterialLayers::kVertexWeightLayerMaskThreshold == REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_LAYER_MASK_THRESHOLD);
          layers.vertexWeightFlags = detailLayerWeights->flags;
          layers.detailNormalWeightChannel = detailLayerWeights->detailNormalWeightChannel;
          layers.layerMaskWeightChannel = detailLayerWeights->layerMaskWeightChannel;
          layers.layerMaskEdgeWidth = detailLayerWeights->layerMaskEdgeWidth;
        }
      }
      if (clearCoat != nullptr) {
        layers.clearCoatWeight = clearCoat->clearCoatWeight;
        layers.clearCoatRoughness = clearCoat->clearCoatRoughness;
        layers.pearlescentColor = tovec3(clearCoat->pearlescentColor);
        layers.pearlescentWeight = clearCoat->pearlescentWeight;
        layers.pearlescentExponent = clearCoat->pearlescentExponent == 0.f ? 3.f : clearCoat->pearlescentExponent;
      }
      layers.sanitize();
      return layers;
    }

    // mappingTint: the albedo tint of a material description (remixapi_MaterialInfoMappingEXT), which multiplies the
    // tint of remixapi_MaterialInfoOpaqueAlbedoTintEXT.
    MaterialData toRtMaterialWithoutTexturePreload(const remixapi_MaterialInfo& info, const float* mappingTint = nullptr) {
      auto extTextureTransform = pnext::find<remixapi_MaterialInfoTextureTransformEXT>(&info);
      const float textureScrollRate = extTextureTransform ? extTextureTransform->textureScrollRate : 0.f;
      const float textureScrollAngle = extTextureTransform ? extTextureTransform->textureScrollAngle : 0.f;
      const Vector2 textureScale = extTextureTransform && extTextureTransform->textureScale_hasvalue
        ? Vector2(extTextureTransform->textureScale_value.x, extTextureTransform->textureScale_value.y)
        : Vector2(1.f);
      const Vector2 textureOffset = extTextureTransform
        ? Vector2(extTextureTransform->textureOffset.x, extTextureTransform->textureOffset.y)
        : Vector2(0.f);
      const float textureRotation = extTextureTransform ? extTextureTransform->textureRotation : 0.f;
      auto extSpriteSheet = pnext::find<remixapi_MaterialInfoSpriteSheetEXT>(&info);
      const bool emissionAnimatedOnly = extSpriteSheet && tobool(extSpriteSheet->emissionAnimatedOnly);

      if (auto extOpaque = pnext::find<remixapi_MaterialInfoOpaqueEXT>(&info)) {
        auto extSubsurface = pnext::find<remixapi_MaterialInfoOpaqueSubsurfaceEXT>(&info);
        auto extSpecGloss = pnext::find<remixapi_MaterialInfoOpaqueSpecGlossEXT>(&info);
        auto extAlbedoTint = pnext::find<remixapi_MaterialInfoOpaqueAlbedoTintEXT>(&info);
        auto extSkyLitParticle = pnext::find<remixapi_MaterialInfoOpaqueSkyLitParticleEXT>(&info);
        const remixapi_MaterialInfoDielectricSpecularEXT* extDielectricSpecular =
          dxvk::remix_material::findDielectricSpecular(info.pNext);
        const remixapi_MaterialInfoSpecularOcclusionEXT* extSpecularOcclusion =
          dxvk::remix_material::findSpecularOcclusion(info.pNext);
        // OpenPBR inputs (remixapi_MaterialInfoOpenPbrEXT); a field group without its flag keeps the defaults.
        const remixapi_MaterialInfoOpenPbrEXT* extOpenPbr = dxvk::remix_material::findOpenPbr(info.pNext);
        const uint32_t openPbrFlags = extOpenPbr != nullptr ? extOpenPbr->flags : 0u;
        const bool openPbrSpecular = (openPbrFlags & REMIXAPI_OPEN_PBR_FLAG_SPECULAR) != 0;
        const bool openPbrCoat = (openPbrFlags & REMIXAPI_OPEN_PBR_FLAG_COAT) != 0;
        const bool openPbrFuzz = (openPbrFlags & REMIXAPI_OPEN_PBR_FLAG_FUZZ) != 0;
        Vector3 albedoTint = extAlbedoTint ? tovec3(extAlbedoTint->albedoTint) : Vector3{ 1.f, 1.f, 1.f };
        if (mappingTint != nullptr) {
          albedoTint.x *= mappingTint[0];
          albedoTint.y *= mappingTint[1];
          albedoTint.z *= mappingTint[2];
        }
        // Upstream introduced these fields at 0.6.5; on the Remix Plus ABI line that is 0.1000.1.
        const bool hasDlssControlMask = s_apiVersion >= REMIXAPI_VERSION_MAKE(0, 1000, 1);
        OpaqueMaterialData opaque {
          {},
          {},
          {},
          {},
          {},
          {},
          {},
          {},
          {},
          {},
          {},
          {},
          {}, // CoatWeightTexture
          {}, // SpecularOcclusionTexture
          extOpaque->anisotropy,
          info.emissiveIntensity,
          tovec3(extOpaque->albedoConstant),
          extOpaque->opacityConstant,
          extOpaque->roughnessConstant,
          extOpaque->metallicConstant,
          tovec3(info.emissiveColorConstant),
          info.emissiveIntensity > 0.f,
          emissionAnimatedOnly, // OpaqueMaterial::EnableEmissionAnimatedOnly (remixapi_MaterialInfoSpriteSheetEXT)
          extSkyLitParticle && extSkyLitParticle->skyLitParticle, // OpaqueMaterial::SkyLitParticle
          info.spriteSheetRow,
          info.spriteSheetCol,
          info.spriteSheetFps,
          tobool(extOpaque->thinFilmThickness_hasvalue),
          tobool(extOpaque->alphaIsThinFilmThickness),
          extOpaque->thinFilmThickness_hasvalue ? extOpaque->thinFilmThickness_value : 200.f, // default OpaqueMaterial::ThinFilmThicknessConstant
          tobool(extOpaque->useDrawCallAlphaState), // OpaqueMaterial::UseLegacyAlphaState
          tobool(extOpaque->blendType_hasvalue),
          extOpaque->blendType_hasvalue ? static_cast<BlendType>(extOpaque->blendType_value) : BlendType::kAlpha,  // default OpaqueMaterial::BlendType
          tobool(extOpaque->invertedBlend),
          static_cast<AlphaTestType>(extOpaque->alphaTestType),
          extOpaque->alphaReferenceValue,
          extOpaque->displaceIn,
          (s_apiVersion >= REMIXAPI_VERSION_MAKE(0, 4, 2)) ? extOpaque->displaceOut : 0.f,
          extSubsurface ? tovec3(extSubsurface->subsurfaceTransmittanceColor) : Vector3{ 0.5f, 0.5f, 0.5f },
          extSubsurface ? extSubsurface->subsurfaceMeasurementDistance : 0.f,
          extSubsurface ? tovec3(extSubsurface->subsurfaceSingleScatteringAlbedo) : Vector3{ 0.5f, 0.5f, 0.5f },
          extSubsurface ? extSubsurface->subsurfaceVolumetricAnisotropy : 0.f,
          extSubsurface ? static_cast<bool>(extSubsurface->subsurfaceDiffusionProfile) : false,
          extSubsurface ? tovec3(extSubsurface->subsurfaceRadius) : Vector3{ 0.5f, 0.5f, 0.5f },
          extSubsurface ? extSubsurface->subsurfaceRadiusScale : 0.f,
          extSubsurface ? extSubsurface->subsurfaceMaxSampleRadius : 0.f,
          info.filterMode,
          info.wrapModeU,
          info.wrapModeV,
          hasDlssControlMask ? tobool(extOpaque->enableDlssControlMask) : true,
          hasDlssControlMask ? extOpaque->dlssControlMaskIntensity : 1.f,
          hasDlssControlMask ? extOpaque->dlssControlMaskToneStrength : 1.f,
          hasDlssControlMask ? extOpaque->dlssControlMaskStructuralStrength : 1.f,
          // Specular/gloss source maps. Only the smoothness encodings
          // are meaningful for a roughness texture; anything else is ignored.
          uint8_t(extSpecGloss &&
                  (extSpecGloss->roughnessEncoding == REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_RED ||
                   extSpecGloss->roughnessEncoding == REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_GREEN)
                  ? extSpecGloss->roughnessEncoding : REMIXAPI_TEXTURE_ENCODING_NONE),
          extSpecGloss ? extSpecGloss->metalStrength : 0.f,
          extSpecGloss ? Vector3{ extSpecGloss->specularMetalLow, extSpecGloss->specularMetalHigh,
                                  extSpecGloss->metalAlbedoLuminanceMax }
                       : Vector3{ 0.35f, 0.65f, 1.f },
          extSpecGloss ? tovec3(extSpecGloss->specularTint) : Vector3{ 0.f, 0.f, 0.f },
          // Per-material albedo texture tint (1,1,1 = none).
          albedoTint,
          textureScrollRate,
          textureScrollAngle,
          textureScale,
          textureOffset,
          textureRotation,
          extDielectricSpecular ? tovec3(extDielectricSpecular->dielectricSpecular) : Vector3{ 0.f, 0.f, 0.f },
          extDielectricSpecular != nullptr && extDielectricSpecular->revision >= 2 &&
            (extDielectricSpecular->flags & REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY) != 0,
          // Specular occlusion. 0 in the struct means 1, so a zero-initialized struct has no effect.
          extSpecularOcclusion && extSpecularOcclusion->occlusionConstant > 0.f ? extSpecularOcclusion->occlusionConstant : 1.f,
          extSpecularOcclusion && extSpecularOcclusion->strength > 0.f ? extSpecularOcclusion->strength : 1.f,
          // OpenPBR inputs (remixapi_MaterialInfoOpenPbrEXT). Without the struct or a group's flag, the defaults.
          (openPbrFlags & REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF) != 0 ? 1 : 0, // BsdfModel
          openPbrSpecular ? extOpenPbr->specularWeight : 1.f, // SpecularWeight
          openPbrSpecular ? tovec3(extOpenPbr->specularColor) : Vector3{ 1.f, 1.f, 1.f }, // SpecularColor
          openPbrSpecular ? extOpenPbr->specularIor : 1.5f, // SpecularIor
          extOpenPbr != nullptr ? extOpenPbr->diffuseRoughness : 0.f, // DiffuseRoughness
          openPbrCoat ? tovec3(extOpenPbr->coatColor) : Vector3{ 1.f, 1.f, 1.f }, // CoatColor
          openPbrCoat && extOpenPbr->coatIor > 0.f ? extOpenPbr->coatIor : 1.5f, // CoatIor
          openPbrCoat ? extOpenPbr->coatDarkening : 0.f, // CoatDarkening
          openPbrCoat ? int(std::min(extOpenPbr->coatWeightTextureChannel, 3u)) : 0, // CoatWeightTextureChannel
          openPbrCoat ? extOpenPbr->coatRoughnessRampMin : 0.f, // CoatRoughnessRampMin
          openPbrCoat ? extOpenPbr->coatRoughnessRampMax : 0.f, // CoatRoughnessRampMax
          openPbrFuzz ? extOpenPbr->fuzzWeight : 0.f, // FuzzWeight
          openPbrFuzz ? tovec3(extOpenPbr->fuzzColor) : Vector3{ 1.f, 1.f, 1.f }, // FuzzColor
          openPbrFuzz ? extOpenPbr->fuzzRoughness : 0.5f, // FuzzRoughness
          extOpenPbr != nullptr && extOpenPbr->thinFilmIor > 0.f ? extOpenPbr->thinFilmIor : 1.5f, // ThinFilmIor
        };
        const OpaqueMaterialLayers layers = toOpaqueMaterialLayers(
          pnext::find<remixapi_MaterialInfoOpaqueDetailLayersEXT>(&info), pnext::find<remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT>(&info),
          pnext::find<remixapi_MaterialInfoOpaqueClearCoatEXT>(&info));
        if (layers.isSet()) {
          opaque.setLayers(layers);
        }
        return MaterialData { opaque };
      }
      if (auto extTranslucent = pnext::find<remixapi_MaterialInfoTranslucentEXT>(&info)) {
        return MaterialData { TranslucentMaterialData {
          {},
          {},
          {},
          extTranslucent->refractiveIndex,
          tovec3(extTranslucent->transmittanceColor),
          extTranslucent->transmittanceMeasurementDistance,
          info.emissiveIntensity > 0.f,
          emissionAnimatedOnly, // TranslucentMaterial::EnableEmissionAnimatedOnly (remixapi_MaterialInfoSpriteSheetEXT)
          info.emissiveIntensity,
          tovec3(info.emissiveColorConstant),
          info.spriteSheetRow,
          info.spriteSheetCol,
          info.spriteSheetFps,
          tobool(extTranslucent->thinWallThickness_hasvalue),
          extTranslucent->thinWallThickness_hasvalue ? extTranslucent->thinWallThickness_value : 0.001f, // default TranslucentMaterial::ThinWallThickness
          tobool(extTranslucent->useDiffuseLayer),
          info.filterMode,
          info.wrapModeU,
          info.wrapModeV,
          textureScrollRate,
          textureScrollAngle,
          textureScale,
          textureOffset,
          textureRotation,
        } };
      }
      if (auto extPortal = pnext::find<remixapi_MaterialInfoPortalEXT>(&info)) {
        return MaterialData { RayPortalMaterialData {
          {},
          {}, // unused
          extPortal->rayPortalIndex,
          info.spriteSheetRow,
          info.spriteSheetCol,
          info.spriteSheetFps,
          extPortal->rotationSpeed,
          info.emissiveIntensity > 0.f,
          info.emissiveIntensity,
          info.filterMode,
          info.wrapModeU,
          info.wrapModeV,
        } };
      }

      assert(0);
      return MaterialData { OpaqueMaterialData {} };
    }

    // --
    frontend::CameraView toCameraView(remixapi_CameraType from) {
      switch (from) {
      case REMIXAPI_CAMERA_TYPE_WORLD: return frontend::CameraView::Main;
      case REMIXAPI_CAMERA_TYPE_VIEW_MODEL: return frontend::CameraView::ViewModel;
      case REMIXAPI_CAMERA_TYPE_SKY: return frontend::CameraView::Sky;
      default: assert(0); return frontend::CameraView::Main;
      }
    }

    // The camera's view and matrices. Parameterized cameras also carry worldToView in double precision.
    frontend::CameraSetup toCameraSetup(const remixapi_CameraInfo& info) {
      frontend::CameraSetup result;
      result.view = toCameraView(info.type);
      if (auto params = pnext::find<remixapi_CameraInfoParameterizedEXT>(&info)) {
        {
          const auto newViewToWorld = Matrix4d {
           Vector4d{ normalize(tovec3d(params->right)), 0.0 },
           Vector4d{ normalize(tovec3d(params->up)), 0.0 },
           Vector4d{ normalize(tovec3d(params->forward)), 0.0 },
           Vector4d{ tovec3d(params->position), 1.0 },
          };
          result.preciseWorldToView = inverse(newViewToWorld);
          result.worldToView = Matrix4 { *result.preciseWorldToView };
        }
        {
          constexpr bool isLhs = true;
          auto proj = float4x4 {};
          proj.SetupByHalfFovy(
            DegToRad(params->fovYInDegrees) / 2,
            params->aspect,
            params->nearPlane,
            params->farPlane,
            isLhs ? PROJ_LEFT_HANDED : 0);
          static_assert(sizeof(result.viewToProjection) == sizeof(proj));
          memcpy(&result.viewToProjection, &proj, sizeof(float4x4));
        }
        return result;
      }
      result.worldToView = Matrix4 { info.view };
      result.viewToProjection = Matrix4 { info.projection };
      return result;
    }

    // --

    std::optional<RtLightShaping> toRtLightShaping(const remixapi_LightInfoLightShaping* info) {
      if (info) {
        return RtLightShaping::tryCreate(
          true,
          tovec3(info->direction),
          std::cos(DegToRad(info->coneAngleDegrees)),
          info->coneSoftness,
          info->focusExponent
        );
      }

      // Note: Default constructed Light Shaping returned when no info is provided to have a valid but disabled
      // Light Shaping object (different from returning an empty optional here, which means creation of a Light
      // Shaping failed).
      return RtLightShaping{};
    }

    // Returns the remixapi_LightInfoGoboEXT chained from pNext, or null.
    const remixapi_LightInfoGoboEXT* findLightGobo(const void* pNext) {
      struct Header { remixapi_StructType sType; void* pNext; };
      uint32_t walked = 0;
      for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
           h = static_cast<const Header*>(h->pNext), ++walked) {
        if (h->sType == REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT) {
          return reinterpret_cast<const remixapi_LightInfoGoboEXT*>(h);
        }
        if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
          break;
        }
      }
      return nullptr;
    }

    static_assert(sizeof(remixapi_LightInfoGoboEXT) - offsetof(remixapi_LightInfoGoboEXT, bodySize) == 48,
                  "The body of a flat struct is the same on x86 and x64");

    // Attaches the gobo of an API sphere light, see documentation/LightGobos.md.
    // Returns false when the gobo struct holds values the API does not allow.
    bool attachLightGobo(RtLight& light, const remixapi_LightInfoGoboEXT& src, const remixapi_LightInfoLightShaping* shaping) {
      constexpr uint32_t kBody = uint32_t(sizeof(remixapi_LightInfoGoboEXT) - offsetof(remixapi_LightInfoGoboEXT, bodySize));
      const bool finite = std::isfinite(src.up.x) && std::isfinite(src.up.y) && std::isfinite(src.up.z) &&
                          std::isfinite(src.fovDegrees) && std::isfinite(src.rotationDegrees);
      if (src.revision < 1 || src.bodySize < kBody || src.wrapMode > REMIXAPI_LIGHT_GOBO_WRAP_EXTEND || !finite) {
        return false;
      }
      if (src.textureHash == 0) {
        return true;
      }
      // The gobo is projected along the shaping axis, so only sphere lights with shaping can carry one.
      if (shaping == nullptr) {
        ONCE(Logger::warn("Ignoring a light gobo on an API sphere light without shaping. Light gobos need a shaping direction."));
        return true;
      }

      constexpr float kMinFovDegrees = 1.0f;
      constexpr float kMaxFovDegrees = 179.0f;
      const float fovDegrees = src.fovDegrees > 0.0f ? src.fovDegrees : 2.0f * std::abs(shaping->coneAngleDegrees);

      auto gobo = std::make_shared<RtLightGobo>();
      gobo->textureHash = src.textureHash;
      gobo->fovRadians = DegToRad(std::clamp(fovDegrees, kMinFovDegrees, kMaxFovDegrees));
      gobo->rotationRadians = DegToRad(src.rotationDegrees);
      switch (src.wrapMode) {
      case REMIXAPI_LIGHT_GOBO_WRAP_REPEAT: gobo->wrapMode = RtLightGoboWrapMode::Repeat; break;
      case REMIXAPI_LIGHT_GOBO_WRAP_MIRROR: gobo->wrapMode = RtLightGoboWrapMode::Mirror; break;
      case REMIXAPI_LIGHT_GOBO_WRAP_EXTEND: gobo->wrapMode = RtLightGoboWrapMode::Extend; break;
      default: gobo->wrapMode = RtLightGoboWrapMode::Clamp; break;
      }
      gobo->invert = src.invert != 0;
      gobo->useAlpha = src.useAlpha != 0;

      const Vector3 sceneUp = RtxOptions::zUp() ? Vector3(0.0f, 0.0f, 1.0f) : Vector3(0.0f, 1.0f, 0.0f);
      const Vector3 up = tovec3(src.up);
      light.setGobo(std::move(gobo), lengthSqr(up) > 0.0f ? normalize(up) : sceneUp);
      return true;
    }

    std::optional<RtLight> toRtLightShape(const remixapi_LightInfo& info) {
      if (auto src = pnext::find<remixapi_LightInfoUSDEXT>(&info)) {
        if (auto lightData = LightData::tryCreate(*src)) {
          return lightData->toRtLight();
        }
        return {};
      }
      if (auto src = pnext::find<remixapi_LightInfoSphereEXT>(&info)) {
        const auto shaping = toRtLightShaping(src->shaping_hasvalue ? &src->shaping_value : nullptr);

        if (!shaping.has_value()) {
          return {};
        }

        std::optional<RtLight> light = RtSphereLight::tryCreate(
          tovec3(src->position),
          tovec3(info.radiance),
          src->radius,
          *shaping,
          src->volumetricRadianceScale
        );
        if (light.has_value()) {
          if (const remixapi_LightInfoGoboEXT* gobo = findLightGobo(info.pNext)) {
            if (!attachLightGobo(*light, *gobo, src->shaping_hasvalue ? &src->shaping_value : nullptr)) {
              return {};
            }
          }
        }
        return light;
      }
      if (auto src = pnext::find<remixapi_LightInfoRectEXT>(&info)) {
        const auto shaping = toRtLightShaping(src->shaping_hasvalue ? &src->shaping_value : nullptr);

        if (!shaping.has_value()) {
          return {};
        }

        return RtRectLight::tryCreate(
          tovec3(src->position),
          Vector2{src->xSize, src->ySize},
          tovec3(src->xAxis),
          tovec3(src->yAxis),
          tovec3(src->direction),
          tovec3(info.radiance),
          *shaping,
          src->volumetricRadianceScale
        );
      }
      if (auto src = pnext::find<remixapi_LightInfoDiskEXT>(&info)) {
        const auto shaping = toRtLightShaping(src->shaping_hasvalue ? &src->shaping_value : nullptr);

        if (!shaping.has_value()) {
          return {};
        }

        return RtDiskLight::tryCreate(
          tovec3(src->position),
          Vector2{src->xRadius, src->yRadius},
          tovec3(src->xAxis),
          tovec3(src->yAxis),
          tovec3(src->direction),
          tovec3(info.radiance),
          *shaping,
          src->volumetricRadianceScale
        );
      }
      if (auto src = pnext::find<remixapi_LightInfoCylinderEXT>(&info)) {
        return RtCylinderLight::tryCreate(
          tovec3(src->position),
          src->radius,
          tovec3(src->axis),
          src->axisLength,
          tovec3(info.radiance),
          src->volumetricRadianceScale
        );
      }
      if (auto src = pnext::find<remixapi_LightInfoDistantEXT>(&info)) {
        return RtDistantLight::tryCreate(
          tovec3(src->direction),
          DegToRad(src->angularDiameterDegrees * 0.5f),
          tovec3(info.radiance),
          src->volumetricRadianceScale
        );
      }

      // Note: Return an empty optional if the LightInfo struct does not contain a supported
      // LightInfo extension struct.
      return {};
    }

    // Returns the light with the extensions that every analytical light type takes.
    // Returns an empty optional when the shape or an extension holds values the API does not allow.
    std::optional<RtLight> toRtLight(const remixapi_LightInfo& info) {
      std::optional<RtLight> light = toRtLightShape(info);
      if (light.has_value()) {
        if (const remixapi_LightInfoIndirectEXT* indirect = remix_light::findIndirect(info.pNext)) {
          if (!remix_light::applyIndirect(*light, *indirect)) {
            return {};
          }
        }
      }
      return light;
    }

    // --

    frontend::CameraView categoryToCameraView(remixapi_InstanceCategoryFlags flags) {
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_VIEW_MODEL) {
        return frontend::CameraView::ViewModel;
      }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY) {
        return frontend::CameraView::Sky;
      }
      return frontend::CameraView::Main;
    }

    CategoryFlags toRtCategories(remixapi_InstanceCategoryFlags flags) {
      CategoryFlags result { 0 };
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI                 ){ result.set(InstanceCategories::WorldUI               ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_MATTE              ){ result.set(InstanceCategories::WorldMatte            ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY                      ){ result.set(InstanceCategories::Sky                   ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE                   ){ result.set(InstanceCategories::Ignore                ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_LIGHTS            ){ result.set(InstanceCategories::IgnoreLights          ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ANTI_CULLING      ){ result.set(InstanceCategories::IgnoreAntiCulling     ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_MOTION_BLUR       ){ result.set(InstanceCategories::IgnoreMotionBlur      ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_OPACITY_MICROMAP  ){ result.set(InstanceCategories::IgnoreOpacityMicromap ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ALPHA_CHANNEL     ){ result.set(InstanceCategories::IgnoreAlphaChannel    ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_HIDDEN                   ){ result.set(InstanceCategories::Hidden                ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE                 ){ result.set(InstanceCategories::Particle              ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_BEAM                     ){ result.set(InstanceCategories::Beam                  ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_STATIC             ){ result.set(InstanceCategories::DecalStatic           ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_DYNAMIC            ){ result.set(InstanceCategories::DecalDynamic          ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_SINGLE_OFFSET      ){ result.set(InstanceCategories::DecalSingleOffset     ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_NO_OFFSET          ){ result.set(InstanceCategories::DecalNoOffset         ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_ALPHA_BLEND_TO_CUTOUT    ){ result.set(InstanceCategories::AlphaBlendToCutout    ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_TERRAIN                  ){ result.set(InstanceCategories::Terrain               ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_ANIMATED_WATER           ){ result.set(InstanceCategories::AnimatedWater         ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_MODEL){ result.set(InstanceCategories::ThirdPersonPlayerModel); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_BODY ){ result.set(InstanceCategories::ThirdPersonPlayerBody ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_BAKED_LIGHTING    ){ result.set(InstanceCategories::IgnoreBakedLighting   ); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE_EMITTER)         { result.set(InstanceCategories::ParticleEmitter); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_SMOOTH_NORMALS)            { result.set(InstanceCategories::SmoothNormals); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_HAIR_CARDS)                { result.set(InstanceCategories::HairCards); }
      if (flags & REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING)                { result.set(InstanceCategories::HexTiling); }
      
      static_assert((int)InstanceCategories::Count == 26, "Instance categories changed, please update Remix SDK");
      return result;
    }

    RtxParticleSystemDesc toRtParticleDesc(const remixapi_InstanceInfoParticleSystemLegacyEXT& info) {
      RtxParticleSystemDesc desc {};

      // Lifetimes
      desc.minTimeToLive = info.minTimeToLive;
      desc.maxTimeToLive = info.maxTimeToLive;

      // Initial 
      desc.spawnRatePerSecond = info.spawnRatePerSecond;
      desc.initialVelocityFromMotion = info.initialVelocityFromMotion;
      desc.initialVelocityFromNormal = info.initialVelocityFromNormal;
      desc.initialVelocityConeAngleDegrees = info.initialVelocityConeAngleDegrees;
      desc.gravityForce = info.gravityForce;
      desc.motionTrailMultiplier = info.motionTrailMultiplier;

      // Turbulence
      desc.turbulenceFrequency = info.turbulenceFrequency;
      desc.turbulenceForce = info.turbulenceForce;

      // Convert spawn/target pairs to 2-element animated vectors
      // Color: spawn at index 0, target at index 1
      desc.minColor = { vec4(info.minSpawnColor.x, info.minSpawnColor.y, info.minSpawnColor.z, info.minSpawnColor.w), 
                        vec4(info.minTargetColor.x, info.minTargetColor.y, info.minTargetColor.z, info.minTargetColor.w) };
      desc.maxColor = { vec4(info.maxSpawnColor.x, info.maxSpawnColor.y, info.maxSpawnColor.z, info.maxSpawnColor.w), 
                        vec4(info.maxTargetColor.x, info.maxTargetColor.y, info.maxTargetColor.z, info.maxTargetColor.w) };

      // Size: spawn at index 0, target at index 1
      desc.minSize = { vec2(info.minSpawnSize, info.minSpawnSize), vec2(info.minTargetSize, info.minTargetSize) };
      desc.maxSize = { vec2(info.maxSpawnSize, info.maxSpawnSize), vec2(info.maxTargetSize, info.maxTargetSize) };

      // Rotation speed: spawn at index 0, target at index 1
      desc.minRotationSpeed = { info.minSpawnRotationSpeed, info.minTargetRotationSpeed };
      desc.maxRotationSpeed = { info.maxSpawnRotationSpeed, info.maxTargetRotationSpeed };

      // Velocity: spawn at index 0, target at index 1
      desc.maxVelocity = { vec3(info.maxSpeed, info.maxSpeed, info.maxSpeed), vec3(info.maxSpeed, info.maxSpeed, info.maxSpeed) };

      // Collision
      desc.collisionThickness = info.collisionThickness;
      desc.collisionRestitution = info.collisionRestitution;
      desc.collisionMode = ParticleCollisionMode::Bounce;

      // Counts/flags
      desc.maxNumParticles = info.maxNumParticles;
      desc.useTurbulence = static_cast<uint8_t>(info.useTurbulence);
      desc.alignParticlesToVelocity = static_cast<uint8_t>(info.alignParticlesToVelocity);
      desc.useSpawnTexcoords = static_cast<uint8_t>(info.useSpawnTexcoords);
      desc.enableCollisionDetection = static_cast<uint8_t>(info.enableCollisionDetection);
      desc.enableMotionTrail = static_cast<uint8_t>(info.enableMotionTrail);
      desc.hideEmitter = static_cast<uint8_t>(info.hideEmitter);

      // Types/modes
      desc.billboardType = static_cast<ParticleBillboardType>(info.billboardType);
      desc.spriteSheetMode = ParticleSpriteSheetMode::UseMaterialSpriteSheet;
      desc.randomFlipAxis = ParticleRandomFlipAxis::None;

      return desc;
    }

    RtxParticleSystemDesc toRtParticleDesc(const remixapi_InstanceInfoParticleSystemEXT& info) {
      RtxParticleSystemDesc desc;
      desc.maxNumParticles = info.maxNumParticles;

      // Animated float conversions
      desc.minColor = toAnimatedFloat4D(info.minColor);
      desc.maxColor = toAnimatedFloat4D(info.maxColor);
      desc.minRotationSpeed = toAnimatedFloat1D(info.minRotationSpeed);
      desc.maxRotationSpeed = toAnimatedFloat1D(info.maxRotationSpeed);
      desc.minSize = toAnimatedFloat2D(info.minSize);
      desc.maxSize = toAnimatedFloat2D(info.maxSize);
      desc.maxVelocity = toAnimatedFloat3D(info.maxVelocity);

      desc.minTimeToLive = info.minTimeToLive;
      desc.maxTimeToLive = info.maxTimeToLive;
      desc.initialVelocityFromNormal = info.initialVelocityFromNormal;
      desc.initialVelocityConeAngleDegrees = info.initialVelocityConeAngleDegrees;
      desc.initialVelocityFromMotion = info.initialVelocityFromMotion;
      desc.turbulenceFrequency = info.turbulenceFrequency;
      desc.turbulenceForce = info.turbulenceForce;
      desc.motionTrailMultiplier = info.motionTrailMultiplier;
      desc.spawnRatePerSecond = info.spawnRatePerSecond;
      desc.collisionThickness = info.collisionThickness;
      desc.collisionRestitution = info.collisionRestitution;
      desc.gravityForce = info.gravityForce;
      desc.billboardType = static_cast<ParticleBillboardType>(info.billboardType);
      desc.hideEmitter = static_cast<uint8_t>(info.hideEmitter);
      desc.enableMotionTrail = static_cast<uint8_t>(info.enableMotionTrail);
      desc.useTurbulence = static_cast<uint8_t>(info.useTurbulence);
      desc.alignParticlesToVelocity = static_cast<uint8_t>(info.alignParticlesToVelocity);
      desc.useSpawnTexcoords = static_cast<uint8_t>(info.useSpawnTexcoords);
      desc.enableCollisionDetection = static_cast<uint8_t>(info.enableCollisionDetection);
      desc.dragCoefficient = info.dragCoefficient;
      desc.initialRotationDeviationDegrees = info.initialRotationDeviationDegrees;
      desc.spawnBurstDuration = info.spawnBurstDuration;
      desc.attractorRadius = info.attractorRadius;
      desc.attractorPosition = tovec3(info.attractorPosition);
      desc.attractorForce = info.attractorForce;
      desc.spriteSheetMode = static_cast<ParticleSpriteSheetMode>(info.spriteSheetMode);
      desc.collisionMode = static_cast<ParticleCollisionMode>(info.collisionMode);
      desc.randomFlipAxis = static_cast<ParticleRandomFlipAxis>(info.randomFlipAxis);
      desc.restrictVelocityX = static_cast<uint8_t>(info.restrictVelocityX);
      desc.restrictVelocityY = static_cast<uint8_t>(info.restrictVelocityY);
      desc.restrictVelocityZ = static_cast<uint8_t>(info.restrictVelocityZ);

      return desc;
    }

    frontend::LegacyBlendDesc toLegacyBlendDesc(const remixapi_InstanceInfoBlendEXT& ext, bool vertexColorIsBakedLighting) {
      frontend::LegacyBlendDesc blend;
      blend.alphaTestEnabled = ext.alphaTestEnabled;
      blend.alphaTestReferenceValue = ext.alphaTestReferenceValue;
      blend.alphaTestCompareOp = ext.alphaTestCompareOp;
      blend.alphaBlendEnabled = ext.alphaBlendEnabled;
      blend.srcColorBlendFactor = ext.srcColorBlendFactor;
      blend.dstColorBlendFactor = ext.dstColorBlendFactor;
      blend.colorBlendOp = ext.colorBlendOp;
      blend.srcAlphaBlendFactor = ext.srcAlphaBlendFactor;
      blend.dstAlphaBlendFactor = ext.dstAlphaBlendFactor;
      blend.alphaBlendOp = ext.alphaBlendOp;
      blend.writeMask = ext.writeMask;
      blend.textureColorArg1Source = ext.textureColorArg1Source;
      blend.textureColorArg2Source = ext.textureColorArg2Source;
      blend.textureColorOperation = ext.textureColorOperation;
      blend.textureAlphaArg1Source = ext.textureAlphaArg1Source;
      blend.textureAlphaArg2Source = ext.textureAlphaArg2Source;
      blend.textureAlphaOperation = ext.textureAlphaOperation;
      blend.tFactor = ext.tFactor;
      blend.isTextureFactorBlend = ext.isTextureFactorBlend;
      blend.isVertexColorBakedLighting = vertexColorIsBakedLighting;
      return blend;
    }

    // What the host stated about an instance, in the scene interface's terms. The extension structs are copied, so the
    // description outlives the host's pointers. drawInstance: the description is DrawInstance's, which alone reads the
    // per-frame remixapi_InstanceInfoWindEXT (a retained instance or a description would keep one frame's wind).
    frontend::SceneInstanceDesc toSceneInstanceDesc(const remixapi_InstanceInfo& info, bool drawInstance = false) {
      frontend::SceneInstanceDesc desc;
      desc.mesh = reinterpret_cast<frontend::MeshHandle>(info.mesh);
      desc.objectToWorld = tomat4(info.transform);
      desc.cameraView = categoryToCameraView(info.categoryFlags);
      desc.categories = toRtCategories(info.categoryFlags).raw();
      desc.doubleSided = tobool(info.doubleSided);
      if (auto objectPicking = pnext::find<remixapi_InstanceInfoObjectPickingEXT>(&info)) {
        desc.objectPickingValue = objectPicking->objectPickingValue;
      }
      static_assert(REMIXAPI_INSTANCE_INFO_MAX_BONES_COUNT == kSceneInputMaxBones);
      if (auto palette = pnext::find<remixapi_InstanceInfoBonePaletteEXT>(&info)) {
        // One bone past the limit is copied, as below. checkInstanceInfo has checked the layout and the stride.
        const uint32_t boneCount = std::min(palette->boneCount, kSceneInputMaxBones + 1);
        frontend::SkinningDesc& skinning = desc.skinning.emplace();
        skinning.bones.reserve(boneCount);
        const uint8_t* bytes = static_cast<const uint8_t*>(palette->data);
        for (uint32_t boneIdx = 0; boneIdx < boneCount; boneIdx++) {
          skinning.bones.push_back(tomat4(readPaletteBone(bytes + size_t(boneIdx) * palette->stride, palette->layout)));
        }
        skinning.firstBone = palette->firstBone;
        skinning.usedBones = meshBones(info.mesh);
      } else if (auto extBones = pnext::find<remixapi_InstanceInfoBoneTransformsEXT>(&info)) {
        // One bone past the limit is copied, so the input checks see and count the excess.
        const uint32_t boneCount = std::min(extBones->boneTransforms_count, kSceneInputMaxBones + 1);
        // The first bone and the bone count per vertex stay 0, since the vertices are not known here.
        frontend::SkinningDesc& skinning = desc.skinning.emplace();
        skinning.bones.reserve(boneCount);
        for (uint32_t boneIdx = 0; boneIdx < boneCount; boneIdx++) {
          skinning.bones.push_back(tomat4(extBones->boneTransforms_values[boneIdx]));
        }
        skinning.usedBones = meshBones(info.mesh);
      }
      if (auto extBlend = pnext::find<remixapi_InstanceInfoBlendEXT>(&info)) {
        const bool vertexColorIsBakedLighting = (s_apiVersion >= REMIXAPI_VERSION_MAKE(0, 5, 2))
          ? extBlend->isVertexColorBakedLighting != 0 : RtxOptions::vertexColorIsBakedLighting();
        desc.blend = toLegacyBlendDesc(*extBlend, vertexColorIsBakedLighting);
      }
      if (auto extParticles = pnext::find<remixapi_InstanceInfoParticleSystemEXT>(&info)) {
        desc.particles.emplace(toRtParticleDesc(*extParticles));
      }
      if (auto extParticles = pnext::find<remixapi_InstanceInfoParticleSystemLegacyEXT>(&info)) {
        desc.particles.emplace(toRtParticleDesc(*extParticles));
      }
      if (auto extInstancing = pnext::find<remixapi_InstanceInfoGpuInstancingEXT>(&info)) {
        if (extInstancing->instanceTransforms_count > 0 && extInstancing->instanceTransforms_values) {
          desc.gpuInstancing.reserve(extInstancing->instanceTransforms_count);
          for (uint32_t i = 0; i < extInstancing->instanceTransforms_count; ++i) {
            desc.gpuInstancing.push_back(tomat4(extInstancing->instanceTransforms_values[i]));
          }
        }
      }
      if (auto extMaterialOverride = pnext::find<remixapi_InstanceInfoMaterialOverrideEXT>(&info)) {
        desc.materialOverride = reinterpret_cast<frontend::MaterialHandle>(extMaterialOverride->material);
      }
      // checkInstanceInfo has rejected orders past 255.
      if (auto extDecalOrder = pnext::find<remixapi_InstanceInfoDecalOrderEXT>(&info)) {
        desc.sortOrder = static_cast<uint8_t>(extDecalOrder->sortOrder);
      }
      if (const remixapi_InstanceTintEXT* tint = findInstanceTint(info.pNext)) {
        desc.tint = instanceTint(tint->tint);
      }
      // A deforming mesh is refit every frame, so each instance keeps geometry of its own.
      desc.deforming = isDeformingMesh(info.mesh);
      if (const remixapi_InstanceInfoRayVisibilityEXT* rays = findInstanceRayVisibility(info.pNext)) {
        desc.secondaryRaysOnly = (rays->flags & REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY) != 0;
      }
      // rtx.windDeform: the runtime moves the vertices each frame, so the instance also has geometry of its own.
      const bool readWind = drawInstance &&
        (dxvk::RtxOptions::WindDeform::enable() || dxvk::RtxOptions::WindDeform::instanceShear());
      const remixapi_InstanceInfoWindEXT* wind = readWind ? findInstanceWind(info.pNext) : nullptr;
      desc.wind = instanceWind(wind);
      if (desc.wind.has_value()) {
        desc.deforming = true;
      }
      if (!desc.gpuInstancing.empty()) {
        desc.instanceWind = instanceShearWind(wind);
      }
      return desc;
    }

    frontend::PreparedInstance toPreparedInstance(const remixapi_InstanceInfo& info, bool drawInstance = false) {
      return frontend::prepareInstance(toSceneInstanceDesc(info, drawInstance));
    }
  }
}

namespace {
  // remixapi_AssetKeyEXT. Found by walking the chain: it can extend a mesh or a material, which the
  // typed pnext lookup (one root type per struct) does not allow.
  const remixapi_AssetKeyEXT* findAssetKey(const void* pNext) {
    struct Header { remixapi_StructType sType; void* pNext; };
    uint32_t walked = 0;
    for (const Header* h = static_cast<const Header*>(pNext); h != nullptr; h = static_cast<const Header*>(h->pNext), ++walked) {
      if (walked == remixapi_discovery::kMaxChainLength) {
        static std::atomic<bool> s_warned { false };
        pnext::warnChainTooLong(s_warned, "findAssetKey");
        break;
      }
      if (h->sType == REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) {
        return reinterpret_cast<const remixapi_AssetKeyEXT*>(h);
      }
      if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
        break;
      }
    }
    return nullptr;
  }

  // nameKey: the key derived from assetName (remixapi_asset_name::key) follows the aliases, as the last lookup.
  dxvk::AssetResolver::AssetKey toAssetKey(const remixapi_AssetKeyEXT& ext, bool nameKey) {
    dxvk::AssetResolver::AssetKey key;
    key.key = ext.key;
    if (ext.aliases_values != nullptr && ext.aliases_count > 0) {
      key.aliases.assign(ext.aliases_values, ext.aliases_values + ext.aliases_count);
    }
    if (ext.assetName != nullptr) {
      key.name = ext.assetName;
      const uint64_t named = nameKey ? remixapi_asset_name::key(key.name) : 0;
      if (named != 0 && named != key.key && std::find(key.aliases.begin(), key.aliases.end(), named) == key.aliases.end()) {
        key.aliases.push_back(named);
      }
    }
    return key;
  }

  // Queued after the asset's own create command, so a material's content hash exists when it runs.
  // nameKey adds the key derived from the asset name, which only the v-next mesh calls do.
  void emitAssetKey(dxvk::RemixApiDevice* remixDevice, const void* pNext, uint64_t handle, bool isMesh, bool nameKey = false) {
    const remixapi_AssetKeyEXT* ext = findAssetKey(pNext);
    if (ext == nullptr) {
      return;
    }
    std::lock_guard lock { s_mutex };
    remixDevice->EmitCs([cKey = toAssetKey(*ext, nameKey), handle, isMesh](dxvk::DxvkContext* ctx) mutable {
      auto& assets = ctx->getCommonObjects()->getSceneManager().getAssetReplacer();
      if (isMesh) {
        assets->assetResolver().setMeshKey(handle, std::move(cKey));
      } else if (const dxvk::MaterialData* material = assets->accessExternalMaterial(reinterpret_cast<remixapi_MaterialHandle>(handle))) {
        assets->assetResolver().setMaterialKey(material->getHash(), std::move(cKey));
      }
      assets->noteChangedExternalAsset(handle);
    });
  }

  // Sends the asset key of a light (remixapi_AssetKeyEXT on remixapi_LightInfo) to the render thread, where its light
  // replacement is looked up by it. The caller holds s_mutex.
  void emitLightAssetKey(dxvk::RemixApiDevice* remixDevice, const void* pNext, remixapi_LightHandle handle) {
    const remixapi_AssetKeyEXT* ext = findAssetKey(pNext);
    if (ext == nullptr) {
      return;
    }
    remixDevice->EmitCs([cKey = toAssetKey(*ext, false), handle](dxvk::DxvkContext* ctx) mutable {
      ctx->getCommonObjects()->getSceneManager().getLightManager().setExternalLightKey(handle, std::move(cKey));
    });
  }

  // Drops a queued destroy of a light that is created again, so the create replaces the light and keeps its temporal data.
  // The new light does not inherit the old one's asset key. Called with s_mutex held and before emitLightAssetKey.
  void cancelPendingLightDestroy(dxvk::RemixApiDevice* remixDevice, remixapi_LightHandle handle) {
    if (s_pendingLightDestroys.erase(handle) != 0 && remixDevice != nullptr) {
      remixDevice->EmitCs([handle](dxvk::DxvkContext* ctx) {
        ctx->getCommonObjects()->getSceneManager().getLightManager().setExternalLightKey(handle, {});
      });
    }
  }

  // Runs on the render thread, which owns the texture and scene managers.
  dxvk::DomeLight createDomeLight(dxvk::DxvkContext* ctx, const dxvk::Vector3& radiance, const dxvk::Matrix4& transform,
                                  const std::filesystem::path& texturePath) {
    dxvk::DomeLight domeLight;
    domeLight.radiance = radiance;
    domeLight.worldToLight = inverse(transform);
    if (!texturePath.empty()) {
      auto assetData = dxvk::AssetDataManager::get().findAsset(texturePath.string().c_str());
      if (assetData != nullptr) {
        domeLight.texture = dxvk::TextureRef {
          ctx->getCommonObjects()->getTextureManager().preloadTextureAsset(assetData, dxvk::ColorSpace::AUTO, true) };
      }
    }

    // Ensures a texture stays in VidMem
    uint32_t unused;
    ctx->getCommonObjects()->getSceneManager().trackTexture(domeLight.texture, unused, true, true);
    return domeLight;
  }

  // The light calls that wait for the end of the frame.
  struct PendingLightChanges {
    std::vector<PendingLightCreate> creates;
    std::vector<PendingLightUpdate> updates;
    std::vector<PendingDomeUpdate> domeUpdates;
    std::unordered_set<remixapi_LightHandle> destroys;

    bool empty() const {
      return creates.empty() && updates.empty() && domeUpdates.empty() && destroys.empty();
    }
  };

  // Called with s_mutex held.
  PendingLightChanges takePendingLightChanges() {
    PendingLightChanges changes;
    changes.creates.swap(s_pendingLightCreates);
    changes.updates.swap(s_pendingLightUpdates);
    changes.domeUpdates.swap(s_pendingDomeUpdates);
    changes.destroys.swap(s_pendingLightDestroys);
    return changes;
  }

  // Runs on the render thread. A create takes its light out of the destroys,
  // so a light that is still in there was destroyed after its creates and updates.
  void applyPendingLightChangesOnCs(dxvk::DxvkContext* ctx, const PendingLightChanges& changes) {
    auto& lightMgr = ctx->getCommonObjects()->getSceneManager().getLightManager();
    const auto isDestroyed = [&changes](remixapi_LightHandle handle) { return changes.destroys.count(handle) != 0; };

    for (const remixapi_LightHandle handle : changes.destroys) {
      lightMgr.unregisterPersistentExternalLight(handle);
      lightMgr.removeExternalLight(handle);
    }
    for (const PendingLightCreate& create : changes.creates) {
      if (isDestroyed(create.handle)) {
        continue;
      }
      if (create.isDome) {
        lightMgr.addExternalDomeLight(create.handle, createDomeLight(ctx, create.radiance, create.transform, create.texturePath));
      } else if (create.rtLight.has_value()) {
        lightMgr.addExternalLight(create.handle, *create.rtLight);
      }
      lightMgr.registerPersistentExternalLight(create.handle);
      lightMgr.addExternalLightInstance(create.handle);
    }
    for (const PendingLightUpdate& update : changes.updates) {
      if (isDestroyed(update.handle) || !update.rtLight.has_value()) {
        continue;
      }
      lightMgr.registerPersistentExternalLight(update.handle);
      lightMgr.addExternalLight(update.handle, *update.rtLight);
      lightMgr.addExternalLightInstance(update.handle);
    }
    for (const PendingDomeUpdate& update : changes.domeUpdates) {
      if (isDestroyed(update.handle)) {
        continue;
      }
      lightMgr.registerPersistentExternalLight(update.handle);
      lightMgr.addExternalDomeLight(update.handle, createDomeLight(ctx, update.radiance, update.transform, update.texturePath));
      lightMgr.addExternalLightInstance(update.handle);
    }
  }

  // Returns a hash of everything a material's conversion and asset key read from its description.
  // A field that the conversion reads must be added here, or a change of only that field is dropped as a repeat.
  uint64_t materialDigest(const remixapi_MaterialInfo& info) {
    XXH64_hash_t digest = 0;
    const auto bytes = [&digest](const void* data, size_t size) {
      if (size != 0) {
        digest = XXH64(data, size, digest);
      }
    };
    const auto pod = [&bytes](const auto& value) { bytes(&value, sizeof(value)); };
    const auto path = [&bytes, &pod](remixapi_Path value) {
      const size_t length = value != nullptr ? std::wcslen(value) : 0;
      pod(length);
      bytes(value, length * sizeof(wchar_t));
    };

    path(info.albedoTexture);
    path(info.normalTexture);
    path(info.tangentTexture);
    path(info.emissiveTexture);
    pod(info.emissiveIntensity);
    pod(info.emissiveColorConstant);
    pod(info.spriteSheetRow);
    pod(info.spriteSheetCol);
    pod(info.spriteSheetFps);
    pod(info.filterMode);
    pod(info.wrapModeU);
    pod(info.wrapModeV);

    // The sType of each extension keeps a missing extension apart from one that holds the same bytes.
    // The version checks match the conversion, because older hosts pass shorter structs.
    if (auto textureTransform = pnext::find<remixapi_MaterialInfoTextureTransformEXT>(&info)) {
      pod(textureTransform->sType);
      pod(textureTransform->textureScrollRate);
      pod(textureTransform->textureScrollAngle);
      pod(textureTransform->textureScale_hasvalue);
      pod(textureTransform->textureScale_value);
      pod(textureTransform->textureOffset);
      pod(textureTransform->textureRotation);
    }
    if (auto opaque = pnext::find<remixapi_MaterialInfoOpaqueEXT>(&info)) {
      pod(opaque->sType);
      path(opaque->roughnessTexture);
      path(opaque->metallicTexture);
      pod(opaque->anisotropy);
      pod(opaque->albedoConstant);
      pod(opaque->opacityConstant);
      pod(opaque->roughnessConstant);
      pod(opaque->metallicConstant);
      pod(opaque->thinFilmThickness_hasvalue);
      pod(opaque->thinFilmThickness_value);
      pod(opaque->alphaIsThinFilmThickness);
      path(opaque->heightTexture);
      pod(opaque->displaceIn);
      pod(opaque->useDrawCallAlphaState);
      pod(opaque->blendType_hasvalue);
      pod(opaque->blendType_value);
      pod(opaque->invertedBlend);
      pod(opaque->alphaTestType);
      pod(opaque->alphaReferenceValue);
      if (s_apiVersion >= REMIXAPI_VERSION_MAKE(0, 4, 2)) {
        pod(opaque->displaceOut);
      }
      if (s_apiVersion >= REMIXAPI_VERSION_MAKE(0, 1000, 1)) {
        pod(opaque->enableDlssControlMask);
        pod(opaque->dlssControlMaskIntensity);
        pod(opaque->dlssControlMaskToneStrength);
        pod(opaque->dlssControlMaskStructuralStrength);
      }
      if (auto subsurface = pnext::find<remixapi_MaterialInfoOpaqueSubsurfaceEXT>(&info)) {
        pod(subsurface->sType);
        path(subsurface->subsurfaceTransmittanceTexture);
        path(subsurface->subsurfaceThicknessTexture);
        path(subsurface->subsurfaceSingleScatteringAlbedoTexture);
        pod(subsurface->subsurfaceTransmittanceColor);
        pod(subsurface->subsurfaceMeasurementDistance);
        pod(subsurface->subsurfaceSingleScatteringAlbedo);
        pod(subsurface->subsurfaceVolumetricAnisotropy);
        pod(subsurface->subsurfaceDiffusionProfile);
        pod(subsurface->subsurfaceRadius);
        pod(subsurface->subsurfaceRadiusScale);
        pod(subsurface->subsurfaceMaxSampleRadius);
        if (s_apiVersion >= REMIXAPI_VERSION_MAKE(0, 5, 1)) {
          path(subsurface->subsurfaceRadiusTexture);
        }
      }
      if (auto specGloss = pnext::find<remixapi_MaterialInfoOpaqueSpecGlossEXT>(&info)) {
        pod(specGloss->sType);
        pod(specGloss->roughnessEncoding);
        pod(specGloss->metalStrength);
        pod(specGloss->specularMetalLow);
        pod(specGloss->specularMetalHigh);
        pod(specGloss->metalAlbedoLuminanceMax);
        pod(specGloss->specularTint);
      }
      if (auto albedoTint = pnext::find<remixapi_MaterialInfoOpaqueAlbedoTintEXT>(&info)) {
        pod(albedoTint->sType);
        pod(albedoTint->albedoTint);
      }
      if (auto detailLayers = pnext::find<remixapi_MaterialInfoOpaqueDetailLayersEXT>(&info)) {
        pod(detailLayers->sType);
        path(detailLayers->detailNormalTexture);
        pod(detailLayers->detailNormalStrength);
        pod(detailLayers->detailNormalTexcoordScale);
        path(detailLayers->layerMaskTexture);
        pod(detailLayers->layerMaskChannel);
        pod(detailLayers->layerMaskStrength);
        pod(detailLayers->layerAlbedo);
        pod(detailLayers->layerRoughness);
        pod(detailLayers->layerMetallic);
        pod(detailLayers->layerTexcoordScale);
      }
      if (auto detailLayerWeights = pnext::find<remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT>(&info)) {
        pod(detailLayerWeights->sType);
        pod(detailLayerWeights->flags);
        pod(detailLayerWeights->detailNormalWeightChannel);
        pod(detailLayerWeights->layerMaskWeightChannel);
        pod(detailLayerWeights->layerMaskEdgeWidth);
      }
      // Only a true flag enters the key, as it only then changes the material.
      if (auto skyLitParticle = pnext::find<remixapi_MaterialInfoOpaqueSkyLitParticleEXT>(&info);
          skyLitParticle && skyLitParticle->skyLitParticle) {
        pod(skyLitParticle->sType);
      }
      if (auto clearCoat = pnext::find<remixapi_MaterialInfoOpaqueClearCoatEXT>(&info)) {
        pod(clearCoat->sType);
        pod(clearCoat->clearCoatWeight);
        pod(clearCoat->clearCoatRoughness);
        pod(clearCoat->pearlescentColor);
        pod(clearCoat->pearlescentWeight);
        pod(clearCoat->pearlescentExponent);
      }
    } else if (auto translucent = pnext::find<remixapi_MaterialInfoTranslucentEXT>(&info)) {
      pod(translucent->sType);
      path(translucent->transmittanceTexture);
      pod(translucent->refractiveIndex);
      pod(translucent->transmittanceColor);
      pod(translucent->transmittanceMeasurementDistance);
      pod(translucent->thinWallThickness_hasvalue);
      pod(translucent->thinWallThickness_value);
      pod(translucent->useDiffuseLayer);
    } else if (auto portal = pnext::find<remixapi_MaterialInfoPortalEXT>(&info)) {
      pod(portal->sType);
      pod(portal->rayPortalIndex);
      pod(portal->rotationSpeed);
    }

    if (const remixapi_MaterialInfoMappingEXT* mapping = dxvk::remix_material::findMapping(info.pNext)) {
      pod(mapping->sType);
      bytes(&mapping->bodySize, sizeof(*mapping) - offsetof(remixapi_MaterialInfoMappingEXT, bodySize));
    }

    if (const remixapi_MaterialInfoMappingAlbedoEXT* albedo = dxvk::remix_material::findMappingAlbedo(info.pNext)) {
      // A revision 1 body is shorter than the struct, so the body is copied into a zeroed struct first.
      constexpr size_t kBodyOffset = offsetof(remixapi_MaterialInfoMappingAlbedoEXT, bodySize);
      remixapi_MaterialInfoMappingAlbedoEXT body = {};
      std::memcpy(&body.bodySize, &albedo->bodySize,
                  std::min<size_t>(albedo->bodySize, sizeof(body) - kBodyOffset));
      pod(albedo->sType);
      bytes(&body.bodySize, sizeof(body) - kBodyOffset);
    }

    if (const remixapi_MaterialInfoDielectricSpecularEXT* specular = dxvk::remix_material::findDielectricSpecular(info.pNext)) {
      pod(specular->sType);
      bytes(&specular->bodySize, sizeof(*specular) - offsetof(remixapi_MaterialInfoDielectricSpecularEXT, bodySize));
    }

    if (const remixapi_MaterialInfoSpecularOcclusionEXT* occlusion = dxvk::remix_material::findSpecularOcclusion(info.pNext)) {
      constexpr size_t kBodyOffset = offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, bodySize);
      remixapi_MaterialInfoSpecularOcclusionEXT body{};
      std::memcpy(&body.bodySize, &occlusion->bodySize,
                  std::min<size_t>(occlusion->bodySize, sizeof(body) - kBodyOffset));
      pod(occlusion->sType);
      bytes(&body.bodySize, sizeof(body) - kBodyOffset);
    }

    if (const remixapi_MaterialInfoOpenPbrEXT* openPbr = dxvk::remix_material::findOpenPbr(info.pNext)) {
      pod(openPbr->sType);
      bytes(&openPbr->bodySize, sizeof(*openPbr) - offsetof(remixapi_MaterialInfoOpenPbrEXT, bodySize));
    }

    if (const remixapi_AssetKeyEXT* assetKey = findAssetKey(info.pNext)) {
      pod(assetKey->sType);
      pod(assetKey->key);
      if (assetKey->aliases_values != nullptr) {
        bytes(assetKey->aliases_values, assetKey->aliases_count * sizeof(uint64_t));
      }
      if (assetKey->assetName != nullptr) {
        bytes(assetKey->assetName, std::strlen(assetKey->assetName));
      }
    }
    return digest;
  }

  remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateMaterial(
    const remixapi_MaterialInfo* info,
    remixapi_MaterialHandle* out_handle) try {
    REMIX_FORK_RECORD(CreateMaterial, info, out_handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::CreateMaterial, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_MATERIAL_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_MATERIAL, info->pNext);
    static_assert(sizeof(remixapi_MaterialHandle) == sizeof(info->hash));
    auto handle = reinterpret_cast<remixapi_MaterialHandle>(info->hash);
    if (!handle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // A material description maps the textures of an opaque material.
    dxvk::remix_material::Plan plan;
    const remixapi_MaterialInfoMappingEXT* mapping = dxvk::remix_material::findMapping(info->pNext);
    if (mapping != nullptr) {
      if (pnext::find<remixapi_MaterialInfoOpaqueEXT>(info) == nullptr) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const remixapi_ErrorCode status =
        dxvk::remix_material::makePlan(*mapping, dxvk::remix_material::findMappingAlbedo(info->pNext), info->hash, plan);
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        return status;
      }
      static std::atomic<bool> s_mappingWarned { false };
      if (dxvk::ApiRecorder::shouldRecord() && !s_mappingWarned.exchange(true)) {
        dxvk::Logger::warn("[ApiRecord] Material descriptions (remixapi_MaterialInfoMappingEXT) are not recorded. "
                           "The recording replays those materials with their own fields.");
      }
    }

    const uint64_t digest = materialDigest(*info);

    // async load
    {
    std::lock_guard lock { s_mutex };

    // A repeat of the live description returns here, so the material's users do not rebuild.
    auto [live, isNew] = s_liveMaterials.try_emplace(handle);
    if (!isNew && live->second.description == digest) {
      *out_handle = handle;
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    // The new description counts as live only once its command is queued, so a repeat after a failure runs in full.
    dxvk::RollbackGuard undoRegistration { [handle, wasLive = !isNew]() {
      if (!wasLive) {
        s_liveMaterials.erase(handle);
      }
    } };
    const dxvk::ApiMaterialSummary summary { digest, dxvk::apiMaterialRebuildState(*info, s_apiVersion), dxvk::apiMaterialKind(*info) };

    dxvk::MaterialData materialData = convert::toRtMaterialWithoutTexturePreload(*info, mapping != nullptr ? plan.albedoTint : nullptr);
    auto preload = convert::makePreloadSource(*info);
    if (mapping != nullptr) {
      convert::applyMapping(preload, plan);
    }
    // The mapping's textures are made before the material that names them, and a material made again drops the ones
    // it made before.
    remixDevice->EmitCs([cHandle = handle,
                         cMaterialData = std::move(materialData),
                         cPreloadSrc = std::move(preload),
                         cPlan = std::move(plan)](dxvk::DxvkContext* ctx) {
      dxvk::remix_material::runPlan(*ctx, reinterpret_cast<uint64_t>(cHandle), cPlan);
      auto& assets = ctx->getCommonObjects()->getSceneManager().getAssetReplacer();
      assets->makeMaterialWithTexturePreload(
        *ctx,
        cHandle,
        convert::toRtMaterialFinalized(*ctx, cMaterialData, cPreloadSrc));
      assets->setExternalMaterialVertexColor(cHandle, cPlan.vertexColor);
    });
    live->second = summary;
    undoRegistration.commit();
    }
    emitAssetKey(remixDevice, info->pNext, info->hash, false);

    *out_handle = handle;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateMaterial")

  uint64_t sceneCommandsIssued(dxvk::RemixApiDevice* remixDevice) {
    return dxvk::sceneCommandsIssued(*remixDevice->GetDXVKDevice());
  }

  remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyMaterial(
    remixapi_MaterialHandle handle) try {
    REMIX_FORK_RECORD(DestroyMaterial, handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DestroyMaterial, 1 }; // rtx.profile.detailedLogging
    if (auto remixDevice = tryAsDxvk()) {
      std::lock_guard lock { s_mutex };
      s_liveMaterials.erase(handle);
      // Retained commands queued before this call apply first.
      remixDevice->EmitCs([cHandle = handle, cBound = sceneCommandsIssued(remixDevice)](dxvk::DxvkContext* ctx) {
        static_cast<dxvk::RtxContext*>(ctx)->drainSceneCommands(cBound);
        auto& assets = ctx->getCommonObjects()->getSceneManager().getAssetReplacer();
        dxvk::remix_material::releaseMaterial(*ctx, reinterpret_cast<uint64_t>(cHandle));
        assets->destroyExternalMaterial(cHandle);
        ctx->getCommonObjects()->getSceneManager().forgetLiveMaterial(cHandle);
      });
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
  } REMIXAPI_CATCH("DestroyMaterial")

  // Skinned meshes are re-read by GPU skinning every frame, so their buffers
  // live in device memory, filled once from the host copy on the command
  // stream (the policy UsdMod applies to its dynamic meshes). Static meshes
  // stay host-visible: Remix copies them into its own device-local geometry
  // buffers when it builds them and does not read the source again.
  struct StagedMeshBuffer {
    dxvk::Rc<dxvk::DxvkBuffer> dst;
    dxvk::Rc<dxvk::DxvkBuffer> src;
  };

  dxvk::Rc<dxvk::DxvkBuffer> stageToDeviceLocal(dxvk::DxvkDevice* device,
      const dxvk::Rc<dxvk::DxvkBuffer>& host, std::vector<StagedMeshBuffer>& staged,
      VkBufferUsageFlags extraUsage = 0) {
    if (host == nullptr) {
      return host;
    }
    dxvk::DxvkBufferCreateInfo info = host->info();
    info.usage |= extraUsage;
    auto local = device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
      dxvk::DxvkMemoryStats::Category::RTXBuffer,
      extraUsage != 0 ? "Remix API static mesh buffer" : "Remix API skinned mesh buffer");
    staged.push_back({ local, host });
    return local;
  }

  // rtx.hostImport.refreshGeometryInPlace: a physical slice written on the calling thread, made current on the command
  // stream.
  struct SlotRename {
    dxvk::Rc<dxvk::DxvkBuffer> buffer;
    dxvk::DxvkBufferSliceHandle slice;
  };

  // Logs the [MeshRefresh] counters once per kRefreshLogInterval refreshes that went through the option.
  void noteRefreshCounters() {
    constexpr uint64_t kRefreshLogInterval = 4096;
    const uint64_t inPlace = s_refreshInPlace.load(std::memory_order_relaxed);
    const uint64_t allocated = s_refreshAllocated.load(std::memory_order_relaxed);
    if (inPlace + allocated < kRefreshLogInterval) {
      return;
    }
    const uint64_t bytes = s_refreshBytes.exchange(0, std::memory_order_relaxed);
    s_refreshInPlace.fetch_sub(inPlace, std::memory_order_relaxed);
    s_refreshAllocated.fetch_sub(allocated, std::memory_order_relaxed);
    dxvk::Logger::info(dxvk::str::format("[MeshRefresh] last ", inPlace + allocated, " refreshed surfaces: ", inPlace,
                                         " written in place, ", allocated, " allocated new buffers, ",
                                         (bytes + 512 * 1024) / (1024 * 1024), " MiB copied"));
  }

  void copyStagedMeshBuffers(dxvk::DxvkContext* ctx, const std::vector<StagedMeshBuffer>& staged) {
    for (const auto& s : staged) {
      ctx->copyBuffer(s.dst, 0, s.src, 0, s.src->info().size);
    }
  }

  remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateMesh(
    const remixapi_MeshInfo* info,
    remixapi_MeshHandle* out_handle) try {
    REMIX_FORK_RECORD(CreateMesh, info, out_handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::CreateMesh, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_MESH_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_MESH, info->pNext);
    static_assert(sizeof(remixapi_MeshHandle) == sizeof(info->hash));
    auto handle = reinterpret_cast<remixapi_MeshHandle>(info->hash);
    if (!handle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    emitAssetKey(remixDevice, info->pNext, info->hash, true);

    // Opt-in in-place geometry refresh: the caller is re-submitting a mesh that
    // is already registered under this hash, with identical topology but moved
    // vertex positions (for example facial morphs). Keeping the hash -- and therefore the
    // handle, the external-draw identity hash, and the spatial-map hash --
    // stable is what preserves the instance's previous-frame correspondence.
    const bool refreshGeometry = pnext::find<remixapi_MeshInfoRefreshGeometryEXT>(info) != nullptr;

    // A re-create of a live handle without the refresh extension is dropped by
    // AssetReplacer::registerExternalMesh; drop it here, before the buffers and copies.
    if (!refreshGeometry && dxvk::RtxOptions::HostImport::skipRepeatedMeshCreate()) {
      std::lock_guard lock { s_mutex };
      if (s_liveMeshHandles.count(handle) != 0) {
        countInput(dxvk::SceneInput::LiveMesh);
        *out_handle = handle;
        return REMIXAPI_ERROR_CODE_SUCCESS;
      }
    }

    auto allocatedSurfaces = std::vector<dxvk::RasterGeometry> {};
    auto stagedBuffers = std::vector<StagedMeshBuffer> {};
    auto slotRenames = std::vector<SlotRename> {};
    dxvk::RollbackGuard freeSlotRenames { [&slotRenames]() {
      for (const SlotRename& rename : slotRenames) {
        rename.buffer->freeSlice(rename.slice);
      }
    } };
    uint32_t usedBones = 0;
    bool blendIndexFixed = false;
    const bool refreshInPlace = refreshGeometry && dxvk::RtxOptions::HostImport::refreshGeometryInPlace();
    const bool deviceLocalStatic = dxvk::RtxOptions::HostImport::deviceLocalStaticMeshes();

    for (size_t i = 0; i < info->surfaces_count && info->surfaces_values != nullptr; i++) {
      const remixapi_MeshInfoSurfaceTriangles& src = info->surfaces_values[i];
      const dxvk::SceneInput rejected = checkSurface(src);
      if (rejected != dxvk::SceneInput::Count) {
        countInput(rejected);
        continue;
      }
      warnTrailingVertices(handle, i, src);

      const size_t vertexDataSize = sizeInBytes(src.vertices_values, src.vertices_count);
      const size_t indexDataSize = sizeInBytes(src.indices_values, src.indices_count);

      auto allocBuffer = [](dxvk::RemixApiDevice* device, size_t sizeInBytes) -> dxvk::Rc<dxvk::DxvkBuffer> {
        if (sizeInBytes == 0) {
          return {};
        }
        auto bufferInfo = dxvk::DxvkBufferCreateInfo {};
        {
          bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
          bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
          bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
          bufferInfo.size = dxvk::align(sizeInBytes, dxvk::CACHE_LINE_SIZE);
        }
        return device->GetDXVKDevice()->createBuffer(
            bufferInfo,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
            dxvk::DxvkMemoryStats::Category::RTXBuffer,
           "Remix API mesh buffer");
      };

      // rtx.hostImport.refreshGeometryInPlace: pick the surface's path (rtx_mesh_refresh.h).
      dxvk::mesh_refresh::SurfacePath path = dxvk::mesh_refresh::SurfacePath::Usual;
      dxvk::Rc<dxvk::DxvkBuffer> vertexBuffer;
      dxvk::Rc<dxvk::DxvkBuffer> indexBuffer;
      if (refreshInPlace) {
        dxvk::mesh_refresh::SurfaceInput in;
        in.refresh = true;
        in.optionOn = true;
        in.skinned = src.skinning_hasvalue;
        in.deviceLocalStatic = deviceLocalStatic;
        in.vertexBytes = vertexDataSize;
        in.indexBytes = indexDataSize;
        std::lock_guard lock { s_mutex };
        auto found = s_refreshSlots.find(handle);
        if (found != s_refreshSlots.end() && i < found->second.size() && found->second[i].vertexBuffer != nullptr) {
          const RefreshSlot& slot = found->second[i];
          in.haveSlot = true;
          in.slotVertexBytes = slot.vertexBytes;
          in.slotIndexBytes = slot.indexBytes;
          path = dxvk::mesh_refresh::chooseSurfacePath(in);
          if (path == dxvk::mesh_refresh::SurfacePath::InPlace) {
            vertexBuffer = slot.vertexBuffer;
            indexBuffer = slot.indexBuffer;
          }
        } else {
          path = dxvk::mesh_refresh::chooseSurfacePath(in);
        }
      }

      dxvk::Rc<dxvk::DxvkBuffer> skinningBuffer = nullptr;
      auto vertexSlice = dxvk::DxvkBufferSlice {};
      auto indexSlice = dxvk::DxvkBufferSlice {};
      // remixapi_MeshInfoSecondaryTexcoordEXT, written into the vertices on both paths.
      const remixapi_Float2D* secondaryTexcoords = findSecondaryTexcoords(*info, i, src.vertices_count);
      if (path == dxvk::mesh_refresh::SurfacePath::InPlace) {
        // Write a fresh physical slice of the slot's buffers. The command stream makes it current before this
        // refresh's geometry is registered (SlotRename), so earlier frames keep reading their own slices.
        const dxvk::DxvkBufferSliceHandle vertexPhys = vertexBuffer->allocSlice();
        memcpy(vertexPhys.mapPtr, src.vertices_values, vertexDataSize);
        slotRenames.push_back({ vertexBuffer, vertexPhys });
        uint32_t* indexDst = nullptr;
        if (indexDataSize > 0) {
          const dxvk::DxvkBufferSliceHandle indexPhys = indexBuffer->allocSlice();
          memcpy(indexPhys.mapPtr, src.indices_values, indexDataSize);
          slotRenames.push_back({ indexBuffer, indexPhys });
          indexDst = static_cast<uint32_t*>(indexPhys.mapPtr);
        }
        fixSurface(static_cast<remixapi_HardcodedVertex*>(vertexPhys.mapPtr), src.vertices_count, indexDst, src.indices_count);
        if (secondaryTexcoords != nullptr) {
          writeSecondaryTexcoords(static_cast<remixapi_HardcodedVertex*>(vertexPhys.mapPtr), src.vertices_count, secondaryTexcoords);
        }
        vertexSlice = dxvk::DxvkBufferSlice { vertexBuffer };
        if (indexDataSize > 0) {
          indexSlice = dxvk::DxvkBufferSlice { indexBuffer };
        }
        s_refreshInPlace.fetch_add(1, std::memory_order_relaxed);
        s_refreshBytes.fetch_add(vertexDataSize + indexDataSize, std::memory_order_relaxed);
      } else {
        vertexBuffer = allocBuffer(remixDevice, vertexDataSize);
        indexBuffer = allocBuffer(remixDevice, indexDataSize);

        vertexSlice = dxvk::DxvkBufferSlice { vertexBuffer };
        memcpy(vertexSlice.mapPtr(0), src.vertices_values, vertexDataSize);

        if (indexDataSize > 0) {
          indexSlice = dxvk::DxvkBufferSlice { indexBuffer };
          memcpy(indexSlice.mapPtr(0), src.indices_values, indexDataSize);
        }
        fixSurface(static_cast<remixapi_HardcodedVertex*>(vertexSlice.mapPtr(0)), src.vertices_count,
                   indexDataSize > 0 ? static_cast<uint32_t*>(indexSlice.mapPtr(0)) : nullptr, src.indices_count);
        if (secondaryTexcoords != nullptr) {
          writeSecondaryTexcoords(static_cast<remixapi_HardcodedVertex*>(vertexSlice.mapPtr(0)), src.vertices_count, secondaryTexcoords);
        }

        if (path == dxvk::mesh_refresh::SurfacePath::Allocate) {
          // These buffers stay host-visible (the usual path keeps such a surface host-visible too) and become the
          // surface's slot for its next refresh.
          std::lock_guard lock { s_mutex };
          std::vector<RefreshSlot>& slots = s_refreshSlots[handle];
          if (slots.size() < info->surfaces_count) {
            slots.resize(info->surfaces_count);
          }
          slots[i] = RefreshSlot { vertexBuffer, indexBuffer, vertexDataSize, indexDataSize };
          s_refreshAllocated.fetch_add(1, std::memory_order_relaxed);
          s_refreshBytes.fetch_add(vertexDataSize + indexDataSize, std::memory_order_relaxed);
        }
      }

      auto blendWeightsSlice = dxvk::DxvkBufferSlice {};
      auto blendIndicesSlice = dxvk::DxvkBufferSlice {};
      if (src.skinning_hasvalue) {
        size_t wordsPerCompressedTuple = dxvk::divCeil(src.skinning_value.bonesPerVertex, 4u);
        size_t sizeInBytes_weights = sizeInBytes(src.skinning_value.blendWeights_values, src.skinning_value.blendWeights_count);
        size_t sizeInBytes_indices = src.vertices_count * wordsPerCompressedTuple * sizeof(uint32_t);

        skinningBuffer = allocBuffer(remixDevice, sizeInBytes_weights + sizeInBytes_indices);

        // Encode bone indices into compressed byte form
        auto compressedBlendIndices = std::vector<uint32_t> {};
        compressedBlendIndices.resize(src.vertices_count * wordsPerCompressedTuple);
        for (size_t vert = 0; vert < src.vertices_count; vert++) {
          const uint32_t* dstCompressed = &compressedBlendIndices[vert * wordsPerCompressedTuple];
          const uint32_t* blendIndicesStorage = &src.skinning_value.blendIndices_values[vert * src.skinning_value.bonesPerVertex];

          for (int j = 0; j < src.skinning_value.bonesPerVertex; j += 4) {
            uint32_t vertIndices = 0;
            for (int k = 0; k < 4 && j + k < src.skinning_value.bonesPerVertex; ++k) {
              const uint32_t boneIndex = packableBlendIndex(blendIndicesStorage[j + k], blendIndexFixed);
              usedBones = std::max(usedBones, boneIndex + 1);
              vertIndices |= boneIndex << 8 * k;
            }
            *(uint32_t*) &dstCompressed[j / 4] = vertIndices;
          }
        }

        assert(sizeInBytes_indices == compressedBlendIndices.size() * sizeof(compressedBlendIndices[0]));

        blendWeightsSlice = dxvk::DxvkBufferSlice { skinningBuffer, 0, sizeInBytes_weights };
        blendIndicesSlice = dxvk::DxvkBufferSlice { skinningBuffer, sizeInBytes_weights, sizeInBytes_indices };

        memcpy(blendWeightsSlice.mapPtr(0), src.skinning_value.blendWeights_values, sizeInBytes_weights);
        memcpy(blendIndicesSlice.mapPtr(0), compressedBlendIndices.data(), sizeInBytes_indices);

        dxvk::DxvkDevice* dxvkDevice = remixDevice->GetDXVKDevice().ptr();
        vertexBuffer = stageToDeviceLocal(dxvkDevice, vertexBuffer, stagedBuffers);
        indexBuffer = stageToDeviceLocal(dxvkDevice, indexBuffer, stagedBuffers);
        skinningBuffer = stageToDeviceLocal(dxvkDevice, skinningBuffer, stagedBuffers);
        vertexSlice = dxvk::DxvkBufferSlice { vertexBuffer };
        if (indexDataSize > 0) {
          indexSlice = dxvk::DxvkBufferSlice { indexBuffer };
        }
        blendWeightsSlice = dxvk::DxvkBufferSlice { skinningBuffer, 0, sizeInBytes_weights };
        blendIndicesSlice = dxvk::DxvkBufferSlice { skinningBuffer, sizeInBytes_weights, sizeInBytes_indices };
      } else if (dxvk::RtxOptions::HostImport::deviceLocalStaticMeshes() && indexDataSize > 0) {
        // Static mesh: upload device-local once, marked so its BlasEntry uses these buffers in
        // place; the host-visible copy is freed after the upload.
        dxvk::DxvkDevice* dxvkDevice = remixDevice->GetDXVKDevice().ptr();
        vertexBuffer = stageToDeviceLocal(dxvkDevice, vertexBuffer, stagedBuffers, dxvk::kAliasableGeometryUsage);
        indexBuffer = stageToDeviceLocal(dxvkDevice, indexBuffer, stagedBuffers, dxvk::kAliasableGeometryUsage);
        vertexSlice = dxvk::DxvkBufferSlice { vertexBuffer };
        indexSlice = dxvk::DxvkBufferSlice { indexBuffer };
      }

      auto dst = dxvk::RasterGeometry {};
      {
        dst.externalMaterial = src.material;
        dst.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        dst.cullMode = VK_CULL_MODE_NONE; // this will be overwritten by the instance info at draw time
        dst.frontFace = VK_FRONT_FACE_CLOCKWISE;
        dst.vertexCount = src.vertices_count; assert(src.vertices_count < std::numeric_limits<uint32_t>::max());
        dst.positionBuffer = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, position), sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32B32_SFLOAT };
        dst.normalBuffer = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, normal), sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32B32_SFLOAT };
        dst.texcoordBuffer = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, texcoord), sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32_SFLOAT };
        dst.color0Buffer = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, color), sizeof(remixapi_HardcodedVertex), VK_FORMAT_B8G8R8A8_UNORM };
        if (secondaryTexcoords != nullptr) {
          dst.texcoord1Buffer = dxvk::RasterBuffer { vertexSlice, kSecondaryTexcoordOffset, sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32_SFLOAT };
        }
        if (src.skinning_hasvalue) {
          dst.numBonesPerVertex = src.skinning_value.bonesPerVertex;
          dst.blendWeightBuffer = dxvk::RasterBuffer { blendWeightsSlice, 0, uint32_t(sizeof(float) * src.skinning_value.bonesPerVertex), VK_FORMAT_R32_SFLOAT };
          dst.blendIndicesBuffer = dxvk::RasterBuffer { blendIndicesSlice, 0, uint32_t(sizeof(uint32_t) * dxvk::divCeil(src.skinning_value.bonesPerVertex, 4u)), VK_FORMAT_R8G8B8A8_USCALED };
        }

        dst.indexCount = src.indices_count;
        static_assert(sizeof(src.indices_values[0]) == 4);
        dst.indexBuffer = dxvk::RasterBuffer { indexSlice, 0, sizeof(uint32_t), VK_INDEX_TYPE_UINT32 };
        // look comments in UsdMod::Impl::processMesh, rtx_mod_usd.cpp
        dst.hashes[dxvk::HashComponents::Indices] = dst.hashes[dxvk::HashComponents::VertexPosition] = hack_getNextGeomHash();
        dst.hashes[dxvk::HashComponents::VertexTexcoord] = hack_getNextGeomHash();
        dst.hashes[dxvk::HashComponents::GeometryDescriptor] = hack_getNextGeomHash();
        dst.hashes[dxvk::HashComponents::VertexLayout] = hack_getNextGeomHash();
        dst.hashes.precombine();
      }
      allocatedSurfaces.push_back(std::move(dst));
    }
    if (blendIndexFixed) {
      countInput(dxvk::SceneInput::BoneIndex);
    }
    if (allocatedSurfaces.empty()) {
      if (info->surfaces_count == 0) {
        countInput(dxvk::SceneInput::Empty);
      } else if (info->surfaces_values == nullptr) {
        countInput(dxvk::SceneInput::Data);
      }
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    std::lock_guard lock { s_mutex };
    const bool isNewMesh = s_liveMeshHandles.insert(handle).second;
    dxvk::RollbackGuard undoRegistration { [handle, isNewMesh]() {
      if (isNewMesh) {
        s_liveMeshHandles.erase(handle);
        s_meshBones.erase(handle);
      }
    } };
    if (usedBones != 0) {
      s_meshBones[handle] = usedBones;
    }

    if (refreshInPlace) {
      noteRefreshCounters();
    }

    remixDevice->EmitCs([cHandle = handle, cSurfaces = std::move(allocatedSurfaces),
                         cStaged = std::move(stagedBuffers), cRenames = std::move(slotRenames),
                         cRefresh = refreshGeometry](dxvk::DxvkContext* ctx) mutable {
      for (const SlotRename& rename : cRenames) {
        ctx->invalidateBuffer(rename.buffer, rename.slice);
      }
      copyStagedMeshBuffers(ctx, cStaged);
      dxvk::SceneManager& sceneManager = ctx->getCommonObjects()->getSceneManager();
      if (!sceneManager.getAssetReplacer()->registerExternalMesh(cHandle, std::move(cSurfaces), cRefresh)) {
        sceneManager.sceneInput().add(dxvk::SceneInput::LiveMesh);
      }
    });
    freeSlotRenames.commit();
    undoRegistration.commit();

    *out_handle = handle;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateMesh")

  // Shared builder used by both the synchronous remixapi_CreateMesh path and
  // the batched path (remixapi_CreateMeshBatched) when the render thread
  // materializes deferred pending mesh creates. Allocates host-visible DXVK
  // buffers, memcpys owned vertex/index/skinning data, and fills a vector of
  // dxvk::RasterGeometry ready for registerExternalMesh().
  std::vector<dxvk::RasterGeometry> buildExternalMeshSurfacesFromOwned(
      dxvk::DxvkContext* ctx, const std::vector<OwnedSurface>& surfaces) {
    auto allocatedSurfaces = std::vector<dxvk::RasterGeometry> {};
    allocatedSurfaces.reserve(surfaces.size());
    auto stagedBuffers = std::vector<StagedMeshBuffer> {};

    auto allocBuffer = [](dxvk::RemixApiDevice* device, size_t sizeInBytes) -> dxvk::Rc<dxvk::DxvkBuffer> {
      if (sizeInBytes == 0) {
        return {};
      }
      auto bufferInfo = dxvk::DxvkBufferCreateInfo {};
      bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
      bufferInfo.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
      bufferInfo.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
      bufferInfo.size = dxvk::align(sizeInBytes, dxvk::CACHE_LINE_SIZE);
      return device->GetDXVKDevice()->createBuffer(
          bufferInfo,
          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
          dxvk::DxvkMemoryStats::Category::RTXBuffer,
          "Remix API mesh buffer");
    };

    for (const OwnedSurface& src : surfaces) {
      const size_t vertexDataSize = sizeInBytes(src.vertices.data(), src.vertices.size());
      const size_t indexDataSize = sizeInBytes(src.indices.data(), src.indices.size());

      dxvk::Rc<dxvk::DxvkBuffer> vertexBuffer = allocBuffer(s_dxvkDevice.get(), vertexDataSize);
      dxvk::Rc<dxvk::DxvkBuffer> indexBuffer = allocBuffer(s_dxvkDevice.get(), indexDataSize);
      dxvk::Rc<dxvk::DxvkBuffer> skinningBuffer = nullptr;

      auto vertexSlice = dxvk::DxvkBufferSlice { vertexBuffer };
      if (vertexDataSize > 0) {
        memcpy(vertexSlice.mapPtr(0), src.vertices.data(), vertexDataSize);
      }

      auto indexSlice = dxvk::DxvkBufferSlice {};
      if (indexDataSize > 0) {
        indexSlice = dxvk::DxvkBufferSlice { indexBuffer };
        memcpy(indexSlice.mapPtr(0), src.indices.data(), indexDataSize);
      }

      auto blendWeightsSlice = dxvk::DxvkBufferSlice {};
      auto blendIndicesSlice = dxvk::DxvkBufferSlice {};
      if (src.hasSkinning) {
        size_t wordsPerCompressedTuple = dxvk::divCeil(src.bonesPerVertex, 4u);
        size_t sizeInBytes_weights = sizeInBytes(src.blendWeights.data(), src.blendWeights.size());
        size_t sizeInBytes_indices = src.vertices.size() * wordsPerCompressedTuple * sizeof(uint32_t);

        skinningBuffer = allocBuffer(s_dxvkDevice.get(), sizeInBytes_weights + sizeInBytes_indices);

        auto compressedBlendIndices = std::vector<uint32_t> {};
        compressedBlendIndices.resize(src.vertices.size() * wordsPerCompressedTuple);
        for (size_t vert = 0; vert < src.vertices.size(); vert++) {
          uint32_t* dstCompressed = &compressedBlendIndices[vert * wordsPerCompressedTuple];
          const uint32_t* blendIndicesStorage = &src.blendIndices[vert * src.bonesPerVertex];
          for (uint32_t j = 0; j < src.bonesPerVertex; j += 4) {
            uint32_t vertIndices = 0;
            for (uint32_t k = 0; k < 4 && j + k < src.bonesPerVertex; ++k) {
              vertIndices |= blendIndicesStorage[j + k] << 8 * k;
            }
            dstCompressed[j / 4] = vertIndices;
          }
        }
        assert(sizeInBytes_indices == compressedBlendIndices.size() * sizeof(compressedBlendIndices[0]));

        blendWeightsSlice = dxvk::DxvkBufferSlice { skinningBuffer, 0, sizeInBytes_weights };
        blendIndicesSlice = dxvk::DxvkBufferSlice { skinningBuffer, sizeInBytes_weights, sizeInBytes_indices };
        memcpy(blendWeightsSlice.mapPtr(0), src.blendWeights.data(), sizeInBytes_weights);
        memcpy(blendIndicesSlice.mapPtr(0), compressedBlendIndices.data(), sizeInBytes_indices);

        dxvk::DxvkDevice* dxvkDevice = ctx->getDevice().ptr();
        vertexBuffer = stageToDeviceLocal(dxvkDevice, vertexBuffer, stagedBuffers);
        indexBuffer = stageToDeviceLocal(dxvkDevice, indexBuffer, stagedBuffers);
        skinningBuffer = stageToDeviceLocal(dxvkDevice, skinningBuffer, stagedBuffers);
        vertexSlice = dxvk::DxvkBufferSlice { vertexBuffer };
        if (indexDataSize > 0) {
          indexSlice = dxvk::DxvkBufferSlice { indexBuffer };
        }
        blendWeightsSlice = dxvk::DxvkBufferSlice { skinningBuffer, 0, sizeInBytes_weights };
        blendIndicesSlice = dxvk::DxvkBufferSlice { skinningBuffer, sizeInBytes_weights, sizeInBytes_indices };
      } else if (dxvk::RtxOptions::HostImport::deviceLocalStaticMeshes() && indexDataSize > 0) {
        // Same as remixapi_CreateMesh: device-local, aliasable by the BlasEntry.
        dxvk::DxvkDevice* dxvkDevice = ctx->getDevice().ptr();
        vertexBuffer = stageToDeviceLocal(dxvkDevice, vertexBuffer, stagedBuffers, dxvk::kAliasableGeometryUsage);
        indexBuffer = stageToDeviceLocal(dxvkDevice, indexBuffer, stagedBuffers, dxvk::kAliasableGeometryUsage);
        vertexSlice = dxvk::DxvkBufferSlice { vertexBuffer };
        indexSlice = dxvk::DxvkBufferSlice { indexBuffer };
      }

      auto dst = dxvk::RasterGeometry {};
      dst.externalMaterial = src.material;
      dst.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      dst.cullMode = VK_CULL_MODE_NONE; // this will be overwritten by the instance info at draw time
      dst.frontFace = VK_FRONT_FACE_CLOCKWISE;
      dst.vertexCount = static_cast<uint32_t>(src.vertices.size());
      assert(src.vertices.size() < std::numeric_limits<uint32_t>::max());
      dst.positionBuffer = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, position), sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32B32_SFLOAT };
      dst.normalBuffer   = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, normal),   sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32B32_SFLOAT };
      dst.texcoordBuffer = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, texcoord), sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32_SFLOAT };
      dst.color0Buffer   = dxvk::RasterBuffer { vertexSlice, offsetof(remixapi_HardcodedVertex, color),    sizeof(remixapi_HardcodedVertex), VK_FORMAT_B8G8R8A8_UNORM };
      if (src.hasSecondaryTexcoords) {
        dst.texcoord1Buffer = dxvk::RasterBuffer { vertexSlice, kSecondaryTexcoordOffset, sizeof(remixapi_HardcodedVertex), VK_FORMAT_R32G32_SFLOAT };
      }
      if (src.hasSkinning) {
        dst.numBonesPerVertex = src.bonesPerVertex;
        dst.blendWeightBuffer  = dxvk::RasterBuffer { blendWeightsSlice, 0, uint32_t(sizeof(float) * src.bonesPerVertex), VK_FORMAT_R32_SFLOAT };
        dst.blendIndicesBuffer = dxvk::RasterBuffer { blendIndicesSlice, 0, uint32_t(sizeof(uint32_t) * dxvk::divCeil(src.bonesPerVertex, 4u)), VK_FORMAT_R8G8B8A8_USCALED };
      }
      dst.indexCount = static_cast<uint32_t>(src.indices.size());
      dst.indexBuffer = dxvk::RasterBuffer { indexSlice, 0, sizeof(uint32_t), VK_INDEX_TYPE_UINT32 };
      // look comments in UsdMod::Impl::processMesh, rtx_mod_usd.cpp
      dst.hashes[dxvk::HashComponents::Indices] = dst.hashes[dxvk::HashComponents::VertexPosition] = hack_getNextGeomHash();
      dst.hashes[dxvk::HashComponents::VertexTexcoord] = hack_getNextGeomHash();
      dst.hashes[dxvk::HashComponents::GeometryDescriptor] = hack_getNextGeomHash();
      dst.hashes[dxvk::HashComponents::VertexLayout] = hack_getNextGeomHash();
      dst.hashes.precombine();

      allocatedSurfaces.push_back(std::move(dst));
    }
    copyStagedMeshBuffers(ctx, stagedBuffers);
    return allocatedSurfaces;
  }

  // Drain s_pendingMeshCreates and register each pending mesh with the asset
  // replacer. Must be called on the render (CS) thread; accepts a DxvkContext.
  void applyPendingMeshCreatesOnCs(dxvk::DxvkContext* ctx, std::vector<PendingMeshCreate>& meshCreates) {
    if (meshCreates.empty()) {
      return;
    }
    dxvk::SceneManager& sceneManager = ctx->getCommonObjects()->getSceneManager();
    for (auto& mesh : meshCreates) {
      auto allocatedSurfaces = buildExternalMeshSurfacesFromOwned(ctx, mesh.surfaces);
      if (!sceneManager.getAssetReplacer()->registerExternalMesh(mesh.handle, std::move(allocatedSurfaces))) {
        sceneManager.sceneInput().add(dxvk::SceneInput::LiveMesh);
      }
    }
  }

  // Flush pending mesh creates immediately on the calling thread via EmitCs.
  // Used from the DrawInstance path to make batched meshes available before
  // the first draw that references them.
  void flushPendingMeshes(dxvk::RemixApiDevice* remixDevice) {
    // Idle check without s_mutex: DrawInstance takes it again right after, so the locked
    // check doubled the lock traffic of every draw when nothing is queued.
    if (dxvk::RtxOptions::HostImport::lockFreeIdleMeshFlush() && !s_hasPendingMeshCreates.load()) {
      return;
    }
    // The creates are emitted under s_mutex, so another thread's draw of one of these meshes, which takes s_mutex
    // after this flush, reaches the command stream after them.
    std::lock_guard lock { s_mutex };
    if (s_pendingMeshCreates.empty()) {
      return;
    }
    std::vector<PendingMeshCreate> meshCreates;
    meshCreates.swap(s_pendingMeshCreates);
    s_hasPendingMeshCreates.store(false);
    auto devLock = remixDevice->LockDevice();
    remixDevice->EmitCs([meshCreates = std::move(meshCreates)](dxvk::DxvkContext* ctx) mutable {
      applyPendingMeshCreatesOnCs(ctx, meshCreates);
    });
  }

  // Batched mesh creation. Unlike remixapi_CreateMesh, this does not allocate
  // DXVK buffers or emit a CS command right away; it instead deep-copies the
  // caller-owned vertex/index/skinning data into s_pendingMeshCreates and
  // lets a later flush (DrawInstance / Present / AutoInstancePersistentLights)
  // materialize the mesh on the render thread. This lets API consumers submit
  // meshes outside a frame boundary without taking the device lock per mesh.
  remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateMeshBatched(
    const remixapi_MeshInfo* info,
    remixapi_MeshHandle* out_handle) try {
    REMIX_FORK_RECORD(CreateMeshBatched, info, out_handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::CreateMeshBatched, 1 }; // rtx.profile.detailedLogging
    if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_MESH_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_MESH, info->pNext);
    static_assert(sizeof(remixapi_MeshHandle) == sizeof(info->hash));
    auto handle = reinterpret_cast<remixapi_MeshHandle>(info->hash);
    if (!handle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (dxvk::RemixApiDevice* keyDevice = tryAsDxvk()) {
      emitAssetKey(keyDevice, info->pNext, info->hash, true);
    }

    if (dxvk::RtxOptions::HostImport::skipRepeatedMeshCreate()) {
      std::lock_guard lock { s_mutex };
      if (s_liveMeshHandles.count(handle) != 0) {
        // The CS would ignore this registration; skip the deep copy.
        countInput(dxvk::SceneInput::LiveMesh);
        *out_handle = handle;
        return REMIXAPI_ERROR_CODE_SUCCESS;
      }
    }

    PendingMeshCreate pending;
    pending.handle = handle;
    pending.hash = info->hash;
    pending.surfaces.reserve(info->surfaces_count);
    uint32_t usedBones = 0;
    bool blendIndexFixed = false;

    for (uint32_t i = 0; i < info->surfaces_count && info->surfaces_values != nullptr; i++) {
      const auto& src = info->surfaces_values[i];
      const dxvk::SceneInput rejected = checkSurface(src);
      if (rejected != dxvk::SceneInput::Count) {
        countInput(rejected);
        continue;
      }
      warnTrailingVertices(handle, i, src);
      OwnedSurface dst;
      dst.material = src.material;

      dst.vertices.resize(src.vertices_count);
      if (src.vertices_count > 0) {
        memcpy(dst.vertices.data(), src.vertices_values, src.vertices_count * sizeof(remixapi_HardcodedVertex));
      }

      dst.indices.resize(src.indices_count);
      if (src.indices_count > 0) {
        memcpy(dst.indices.data(), src.indices_values, src.indices_count * sizeof(uint32_t));
      }
      fixSurface(dst.vertices.data(), src.vertices_count, dst.indices.data(), src.indices_count);
      if (const remixapi_Float2D* secondaryTexcoords = findSecondaryTexcoords(*info, i, src.vertices_count)) {
        writeSecondaryTexcoords(dst.vertices.data(), src.vertices_count, secondaryTexcoords);
        dst.hasSecondaryTexcoords = true;
      }

      dst.hasSkinning = src.skinning_hasvalue;
      if (src.skinning_hasvalue) {
        dst.bonesPerVertex = src.skinning_value.bonesPerVertex;
        dst.blendWeights.resize(src.skinning_value.blendWeights_count);
        if (src.skinning_value.blendWeights_count > 0) {
          memcpy(dst.blendWeights.data(), src.skinning_value.blendWeights_values, src.skinning_value.blendWeights_count * sizeof(float));
        }
        dst.blendIndices.resize(src.skinning_value.blendIndices_count);
        if (src.skinning_value.blendIndices_count > 0) {
          memcpy(dst.blendIndices.data(), src.skinning_value.blendIndices_values, src.skinning_value.blendIndices_count * sizeof(uint32_t));
        }
        for (uint32_t& boneIndex : dst.blendIndices) {
          boneIndex = packableBlendIndex(boneIndex, blendIndexFixed);
          usedBones = std::max(usedBones, boneIndex + 1);
        }
      } else {
        dst.bonesPerVertex = 0;
      }

      pending.surfaces.push_back(std::move(dst));
    }
    if (blendIndexFixed) {
      countInput(dxvk::SceneInput::BoneIndex);
    }
    if (pending.surfaces.empty()) {
      if (info->surfaces_count == 0) {
        countInput(dxvk::SceneInput::Empty);
      } else if (info->surfaces_values == nullptr) {
        countInput(dxvk::SceneInput::Data);
      }
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    {
      std::lock_guard lock { s_mutex };
      const bool isNewMesh = s_liveMeshHandles.insert(handle).second;
      dxvk::RollbackGuard undoRegistration { [handle, isNewMesh]() {
        if (isNewMesh) {
          s_liveMeshHandles.erase(handle);
          s_meshBones.erase(handle);
        }
      } };
      if (usedBones != 0) {
        s_meshBones[handle] = usedBones;
      }
      s_pendingMeshCreates.push_back(std::move(pending));
      s_hasPendingMeshCreates.store(true);
      undoRegistration.commit();
    }

    *out_handle = handle;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateMeshBatched")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyMesh(
    remixapi_MeshHandle handle) try {
    REMIX_FORK_RECORD(DestroyMesh, handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DestroyMesh, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    std::lock_guard lock { s_mutex };
    if (s_liveMeshHandles.erase(handle) == 0) {
      countInput(dxvk::SceneInput::UnknownMesh);
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    s_meshBones.erase(handle);
    s_refreshSlots.erase(handle);
    s_updatableMeshes.erase(handle);
    s_updatableMeshSources.erase(handle);
    if (s_deformingMeshes.erase(handle) != 0) {
      s_deformingMeshCount.fetch_sub(1, std::memory_order_relaxed);
    }
    // A batched create of the handle that is not flushed yet would register it after this destroy.
    const auto pendingEnd = std::remove_if(s_pendingMeshCreates.begin(), s_pendingMeshCreates.end(),
                                           [handle](const PendingMeshCreate& pending) { return pending.handle == handle; });
    s_pendingMeshCreates.erase(pendingEnd, s_pendingMeshCreates.end());
    // Retained commands queued before this call (the destroys of the mesh's instances) apply first.
    remixDevice->EmitCs([cHandle = handle, cBound = sceneCommandsIssued(remixDevice)](dxvk::DxvkContext* ctx) {
      static_cast<dxvk::RtxContext*>(ctx)->drainSceneCommands(cBound);
      ctx->getCommonObjects()->getSceneManager()
        .destroyExternalMesh(dxvk::Rc<dxvk::DxvkContext>(ctx), cHandle);
      ctx->getCommonObjects()->getSceneManager().getAssetReplacer()->assetResolver().eraseMeshKey(
        reinterpret_cast<uint64_t>(cHandle));
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DestroyMesh")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_SetupCamera(
    const remixapi_CameraInfo* info) try {
    REMIX_FORK_RECORD(SetupCamera, info);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::SetupCamera, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!info || info->sType != REMIXAPI_STRUCT_TYPE_CAMERA_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_SETUP_CAMERA, info->pNext);
    std::lock_guard lock { s_mutex };
    // ensure that near plane is not modified, to keep the projection matrix
    // exactly as the client provided, so depth buffers would have expected results,
    // for a client to be able to reproject to world space using the projection matrices
    if (dxvk::RtxOptions::enableNearPlaneOverride()) {
      assert(0);
      const_cast<bool&>(dxvk::RtxOptions::enableNearPlaneOverride()) = false;
    }
    dxvk::frontend::CameraSetup camera = convert::toCameraSetup(*info);
    // rtx.worldOrigin.enable (rtx_fork_camera_origin.h): the host's render origin is read here, on the host's thread,
    // so it travels with this camera through the command stream in order with the host's draws.
    dxvk::Vector3 worldOrigin { 0.f, 0.f, 0.f };
    if (dxvk::WorldOrigin::enable() && dxvk::fork_camera_origin::tryReadWorldOriginOffsetFromGameState(worldOrigin)) {
      camera.worldOrigin = worldOrigin;
    }
    // Frame events the host states (remixapi_CameraInfoFrameEventsEXT). Their bits are the interface's bits.
    static_assert(REMIXAPI_CAMERA_FRAME_EVENT_CAMERA_CUT == dxvk::frontend::kFrameEventCameraCut);
    static_assert(REMIXAPI_CAMERA_FRAME_EVENT_HISTORY_INVALID == dxvk::frontend::kFrameEventHistoryInvalid);
    static_assert(REMIXAPI_CAMERA_FRAME_EVENT_ORIGIN_SHIFT == dxvk::frontend::kFrameEventOriginShift);
    if (auto events = pnext::find<remixapi_CameraInfoFrameEventsEXT>(info)) {
      camera.events = events->flags;
      if (camera.events & REMIXAPI_CAMERA_FRAME_EVENT_ORIGIN_SHIFT) {
        camera.originShift = convert::tovec3(events->originShift);
      }
    }
    auto devLock = remixDevice->LockDevice();
    remixDevice->EmitCs([cCamera = std::move(camera)](dxvk::DxvkContext* ctx) {
      dxvk::frontend::SceneInterface { *static_cast<dxvk::RtxContext*>(ctx) }.setupCamera(cCamera);
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("SetupCamera")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_SetCameraMediumMaterial(
    const remixapi_CameraMediumInfo* info) try {
    REMIX_FORK_RECORD(SetCameraMediumMaterial, info);
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!info || info->sType != REMIXAPI_STRUCT_TYPE_CAMERA_MEDIUM_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    const remixapi_MaterialHandle handle = info->medium;

    std::lock_guard lock { s_mutex };
    remixDevice->EmitCs([handle](dxvk::DxvkContext* ctx) {
      auto& sceneManager = ctx->getCommonObjects()->getSceneManager();
      if (handle == nullptr) {
        sceneManager.clearExternalStartInMediumMaterial();
        return;
      }

      const dxvk::MaterialData* material = sceneManager.getAssetReplacer()->accessExternalMaterial(handle);
      if (material == nullptr) {
        dxvk::Logger::warn("SetCameraMediumMaterial: material handle not found");
        return;
      }
      if (material->getType() != dxvk::MaterialDataType::Translucent) {
        dxvk::Logger::warn("SetCameraMediumMaterial: material must be translucent");
        return;
      }

      sceneManager.setExternalStartInMediumMaterial(*material);
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("SetCameraMediumMaterial")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawInstance(
    const remixapi_InstanceInfo* info) try {
    REMIX_FORK_RECORD(DrawInstance, info);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DrawInstance, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    ScopedCpuProfileZone();

    // Fires beginScene on the first draw of a frame.
    dxvk::fork_hooks::notifyBeginScene();

    // Ensure any meshes queued via remixapi_CreateMeshBatched are registered
    // with the asset replacer before this draw references them. Takes s_mutex
    // itself, so it must run before the lock_guard below.
    flushPendingMeshes(remixDevice);

    if (!info || info->sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_DRAW_INSTANCE, info->pNext);
    const dxvk::SceneInput unreadable = checkInstanceInfo(*info);
    if (unreadable != dxvk::SceneInput::Count) {
      countInput(unreadable);
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // Hoist conversion outside of mutex
    dxvk::frontend::PreparedInstance instance = convert::toPreparedInstance(*info, true);
    if (!instance) {
      countInput(instance.input());
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    std::lock_guard lock { s_mutex };
    if (info->mesh != nullptr && s_deformingMeshCount.load(std::memory_order_relaxed) != 0) {
      emitDeformingReads(remixDevice, info->mesh);
    }
    remixDevice->EmitCs<false>([cInstance = std::move(instance)](dxvk::DxvkContext* dxvkCtx) mutable {
      dxvk::frontend::SceneInterface { *static_cast<dxvk::RtxContext*>(dxvkCtx) }.drawInstance(std::move(cInstance));
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DrawInstance")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateLight(
    const remixapi_LightInfo* info,
    remixapi_LightHandle* out_handle) try {
    REMIX_FORK_RECORD(CreateLight, info, out_handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::CreateLight, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_LIGHT, info->pNext);
    static_assert(sizeof(remixapi_LightHandle) == sizeof(info->hash));
    auto handle = reinterpret_cast<remixapi_LightHandle>(info->hash);
    if (!handle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // async load
    std::lock_guard lock { s_mutex };
    if (auto src = pnext::find<remixapi_LightInfoDomeEXT>(info)) {
      // Special case for dome lights
      auto devLock = remixDevice->LockDevice();
      cancelPendingLightDestroy(remixDevice, handle);
      remixDevice->EmitCs([cHandle = handle,
                          cRadiance = convert::tovec3(info->radiance),
                          cTransform = convert::tomat4(src->transform),
                          cTexturePath = convert::topath(src->colorTexture)]
                          (dxvk::DxvkContext* ctx) {
        auto& lightMgr = ctx->getCommonObjects()->getSceneManager().getLightManager();
        lightMgr.addExternalDomeLight(cHandle, createDomeLight(ctx, cRadiance, cTransform, cTexturePath));
      });
    } else {
      // Regular analytical light handling
      auto rtLight = convert::toRtLight(*info);

      // Note: If the toRtLight conversion process returns an empty optional, the specified LightInfo did
      // not contain the proper arguments to create a light with.
      if (!rtLight.has_value()) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }

      // Set the isDynamic flag from the LightInfo
      rtLight->isDynamic = info->isDynamic;

      // Set the ignoreViewModel flag from the LightInfo
      rtLight->ignoreViewModel = info->ignoreViewModel;

      auto devLock = remixDevice->LockDevice();
      cancelPendingLightDestroy(remixDevice, handle);
      emitLightAssetKey(remixDevice, info->pNext, handle);
      remixDevice->EmitCs([cHandle = handle, cRtLight = *rtLight](dxvk::DxvkContext* ctx) {
        auto& lightMgr = ctx->getCommonObjects()->getSceneManager().getLightManager();
        lightMgr.addExternalLight(cHandle, cRtLight);
      });
    }

    *out_handle = handle;
    // Auto-register for persistent instancing on device
    {
      auto devLock = remixDevice->LockDevice();
      remixDevice->EmitCs([cHandle = handle](dxvk::DxvkContext* ctx) {
        auto& lightMgr = ctx->getCommonObjects()->getSceneManager().getLightManager();
        lightMgr.registerPersistentExternalLight(cHandle);
      });
    }
    s_externalLightApiUsed.store(true, std::memory_order_relaxed);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateLight")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateLightBatched(
    const remixapi_LightInfo* info,
    remixapi_LightHandle* out_handle) try {
    REMIX_FORK_RECORD(CreateLightBatched, info, out_handle);
    // Validate inputs
    if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_LIGHT, info->pNext);
    static_assert(sizeof(remixapi_LightHandle) == sizeof(info->hash));
    auto handle = reinterpret_cast<remixapi_LightHandle>(info->hash);
    if (!handle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // Queue the light creation for batched processing at Present time
    std::lock_guard lock { s_mutex };

    PendingLightCreate pending;
    pending.handle = handle;

    if (auto src = pnext::find<remixapi_LightInfoDomeEXT>(info)) {
      // Dome light
      cancelPendingLightDestroy(tryAsDxvk(), handle);
      pending.isDome = true;
      pending.radiance = convert::tovec3(info->radiance);
      pending.transform = convert::tomat4(src->transform);
      pending.texturePath = convert::topath(src->colorTexture);
    } else {
      // Analytical light
      pending.isDome = false;
      auto rtLight = convert::toRtLight(*info);

      if (!rtLight.has_value()) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }

      // Set the isDynamic flag from the LightInfo
      rtLight->isDynamic = info->isDynamic;

      // Set the ignoreViewModel flag from the LightInfo
      rtLight->ignoreViewModel = info->ignoreViewModel;

      pending.rtLight = std::move(rtLight);

      dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
      cancelPendingLightDestroy(remixDevice, handle);
      if (remixDevice) {
        emitLightAssetKey(remixDevice, info->pNext, handle);
      }
    }

    s_pendingLightCreates.push_back(std::move(pending));
    *out_handle = handle;

    s_externalLightApiUsed.store(true, std::memory_order_relaxed);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateLightBatched")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyLight(
    remixapi_LightHandle handle) try {
    REMIX_FORK_RECORD(DestroyLight, handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DestroyLight, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (handle) {
      std::lock_guard lock { s_mutex };
      s_pendingLightDestroys.insert(handle);
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DestroyLight")


  remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawLightInstance(
    remixapi_LightHandle lightHandle) try {
    REMIX_FORK_RECORD(DrawLightInstance, lightHandle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DrawLightInstance, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!lightHandle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // beginScene on first API submission per frame (lights-only frames)
    dxvk::fork_hooks::notifyBeginScene();

    // async load
    std::lock_guard lock { s_mutex };
    remixDevice->EmitCs([lightHandle](dxvk::DxvkContext* ctx) {
      auto& lightMgr = ctx->getCommonObjects()->getSceneManager().getLightManager();
      lightMgr.addExternalLightInstance(lightHandle);
    });

    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DrawLightInstance")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_SetConfigVariable(
    const char* key,
    const char* value) try {
    REMIX_FORK_RECORD(SetConfigVariable, key, value);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::SetConfigVariable, 1 }; // rtx.profile.detailedLogging
    std::lock_guard lock { s_mutex };

    if (!key || key[0] == '\0' || !value) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    dxvk::RtxOptionImpl* option = dxvk::RtxOptionImpl::getOptionByFullName(key);
    if (!option) {
      return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
    }

    // An empty value leaves the option as it is.
    if (value[0] == '\0') {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!option->canReadConfigValue(value)) {
      // A host may send the same value every frame.
      static std::atomic<uint32_t> s_warningCount { 0 };
      if (s_warningCount.fetch_add(1) < 16) {
        dxvk::Logger::warn(dxvk::str::format("[RemixAPI] SetConfigVariable: ", key, " cannot be set to \"", std::string(value).substr(0, 160), "\"."));
      }
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // Takes the option update mutex. Lock order: s_mutex first.
    dxvk::RtxOptionManager::writeUserValue(*option, value);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("SetConfigVariable")

  // ---- Config layers ------------------------------------------------------------------------------------------

  // Layers a host holds, guarded by s_mutex. The layer registry itself only changes on the CS thread.
  struct HostConfigLayer {
    std::string path;  // The layer key's name: a file's absolute path, or the name of an in-memory layer.
    uint32_t priority = 0;
    dxvk::RtxOptionLayerHostBlend blend;
    bool inMemory = false;
    std::string values;  // An in-memory layer's values, which decide whether a second create can share it.
  };
  std::unordered_map<uint64_t, HostConfigLayer> s_hostConfigLayers;
  uint64_t s_lastHostConfigLayer = 0;

  // Returns the blend that the live handles of a layer combine to.
  // Returns nullopt when no handle is left on the layer.
  std::optional<dxvk::RtxOptionLayerHostBlend> combinedHostBlend(const std::string& path, uint32_t priority) {
    std::optional<dxvk::RtxOptionLayerHostBlend> combined;
    for (const auto& [handle, layer] : s_hostConfigLayers) {
      if (layer.priority == priority && layer.path == path) {
        combined = combined ? dxvk::combineLayerHostBlends(*combined, layer.blend) : layer.blend;
      }
    }
    return combined;
  }

  // CS thread. Takes the option update mutex, because adding or removing a layer writes the options' layer queues and
  // the dirty-option map that remixapi_SetConfigVariable writes from other threads.
  void applyHostConfigBlend(const std::string& path, uint32_t priority, const dxvk::RtxOptionLayerHostBlend& blend) {
    std::lock_guard<std::mutex> optionLock(dxvk::RtxOptionImpl::getUpdateMutex());
    if (dxvk::RtxOptionLayer* layer = dxvk::RtxOptionManager::getLayer({ priority, path })) {
      layer->setHostBlend(blend);
    }
  }

  void releaseHostConfigLayer(const std::string& path, uint32_t priority, const std::optional<dxvk::RtxOptionLayerHostBlend>& remaining) {
    std::lock_guard<std::mutex> optionLock(dxvk::RtxOptionImpl::getUpdateMutex());
    dxvk::RtxOptionLayer* layer = dxvk::RtxOptionManager::getLayer({ priority, path });
    if (layer == nullptr) {
      return;
    }
    if (remaining) {
      layer->setHostBlend(*remaining);
    } else {
      layer->clearHostBlend();
    }
    dxvk::RtxOptionManager::releaseLayer(layer);
  }

  // Shutdown releases the host's layers, or the option values they hold would outlast the host.
  // A device registered over another keeps them, because options are process-wide and the host's handles stay valid.
  void releaseAllHostConfigLayers(dxvk::RemixApiDevice* remixDevice) {
    std::lock_guard lock { s_mutex };
    std::vector<HostConfigLayer> layers;
    layers.reserve(s_hostConfigLayers.size());
    for (auto& [handle, layer] : s_hostConfigLayers) {
      layers.push_back(std::move(layer));
    }
    s_hostConfigLayers.clear();
    if (!layers.empty()) {
      remixDevice->EmitCs([cLayers = std::move(layers)](dxvk::DxvkContext*) {
        for (const HostConfigLayer& layer : cLayers) {
          releaseHostConfigLayer(layer.path, layer.priority, std::nullopt);
        }
      });
    }
  }

  remixapi_ErrorCode REMIXAPI_CALL remixapi_RequestVramCompaction() try {
    REMIX_FORK_RECORD0(RequestVramCompaction);
    return dxvk::fork_hooks::requestVramCompaction(tryAsDxvk());
  } REMIXAPI_CATCH("RequestVramCompaction")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_RequestTextureVramFree() try {
    REMIX_FORK_RECORD0(RequestTextureVramFree);
    return dxvk::fork_hooks::requestTextureVramFree(tryAsDxvk());
  } REMIXAPI_CATCH("RequestTextureVramFree")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_GetVramStats(
      remixapi_VramStats* out_stats) try {
    REMIX_FORK_RECORD(GetVramStats, out_stats);
    return dxvk::fork_hooks::getVramStats(tryAsDxvk(), out_stats);
  } REMIXAPI_CATCH("GetVramStats")

  // The helper body lives in rtx_fork_api_entry.cpp as
  // fork_hooks::mutateTextureHashOption, which takes an add flag.
  // Both call sites hold s_mutex across the call
  // per the lock-ordering rule documented alongside s_mutex.

  remixapi_ErrorCode REMIXAPI_CALL remixapi_AddTextureHash(
    const char* textureCategory,
    const char* textureHash) try {
    REMIX_FORK_RECORD(AddTextureHash, textureCategory, textureHash);
    std::lock_guard lock { s_mutex };
    return dxvk::fork_hooks::mutateTextureHashOption(textureCategory, textureHash, /*add*/ true);
  } REMIXAPI_CATCH("AddTextureHash")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_RemoveTextureHash(
    const char* textureCategory,
    const char* textureHash) try {
    REMIX_FORK_RECORD(RemoveTextureHash, textureCategory, textureHash);
    std::lock_guard lock { s_mutex };
    return dxvk::fork_hooks::mutateTextureHashOption(textureCategory, textureHash, /*add*/ false);
  } REMIXAPI_CATCH("RemoveTextureHash")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateTexture(
    const remixapi_TextureInfo* info,
    remixapi_TextureHandle* out_handle) try {
    REMIX_FORK_RECORD(CreateTexture, info, out_handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::CreateTexture, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (info && info->sType == REMIXAPI_STRUCT_TYPE_TEXTURE_INFO) {
      s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_TEXTURE, info->pNext);
    }
    return dxvk::fork_hooks::createTexture(remixDevice, s_mutex, info, out_handle);
  } REMIXAPI_CATCH("CreateTexture")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyTexture(
    remixapi_TextureHandle handle) try {
    REMIX_FORK_RECORD(DestroyTexture, handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DestroyTexture, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    std::lock_guard lock { s_mutex };
    return dxvk::fork_hooks::destroyTexture(remixDevice, handle);
  } REMIXAPI_CATCH("DestroyTexture")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_pick_RequestObjectPicking(
    const remixapi_Rect2D* pixelRegion,
    PFN_remixapi_pick_RequestObjectPickingUserCallback callback,
    void* callbackUserData) try {
    REMIX_FORK_RECORD(pick_RequestObjectPicking, pixelRegion, callback, callbackUserData);
    if (!pixelRegion || !callback) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    std::lock_guard lock { s_mutex };

    dxvk::ObjectPicking& picking = remixDevice->GetDXVKDevice()->getCommon()
      ->metaDebugView().ObjectPicking;

    picking.request(
      dxvk::Vector2i{ pixelRegion->left, pixelRegion->top },
      dxvk::Vector2i{ pixelRegion->right, pixelRegion->bottom },
      // invoke user's callback on result
      [callback, callbackUserData](std::vector<dxvk::ObjectPickingValue>&& objectPickingValues, std::optional<XXH64_hash_t>) {
        callback(objectPickingValues.data(), uint32_t(objectPickingValues.size()), callbackUserData);
      }
    );
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("pick_RequestObjectPicking")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_pick_HighlightObjects(
    const uint32_t* objectPickingValues_values,
    uint32_t objectPickingValues_count,
    uint8_t colorR,
    uint8_t colorG,
    uint8_t colorB) try {
    REMIX_FORK_RECORD(pick_HighlightObjects, objectPickingValues_values, objectPickingValues_count, colorR, colorG, colorB);
    if (!objectPickingValues_values) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    std::lock_guard lock { s_mutex };

    if (objectPickingValues_count > 0) {
      dxvk::g_customHighlightColor = { colorR, colorG, colorB };

      const auto frameId = remixDevice->GetDXVKDevice()->getCurrentFrameId();
      const auto values = std::vector< dxvk::ObjectPickingValue > {
        objectPickingValues_values,
        objectPickingValues_values + objectPickingValues_count,
      };
      remixDevice->GetDXVKDevice()->getCommon()->metaDebugView().Highlighting
        .requestHighlighting(
          &values,
          dxvk::HighlightColor::FromVariable,
          frameId);   // thread-safe
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("pick_HighlightObjects")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_dxvk_SetDefaultOutput(
    remixapi_dxvk_CopyRenderingOutputType type, const remixapi_Float4D* color) try {
    REMIX_FORK_RECORD_DXVK(SetDefaultOutput, dxvk_SetDefaultOutput, type, color);
    if (!color) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }

    std::lock_guard lock { s_mutex };
    remixDevice->EmitCs([type, cColor = *color](dxvk::DxvkContext* ctx) {
      dxvk::RtxGlobals& globals = ctx->getCommonObjects()->getSceneManager().getGlobals();
      switch (type) {
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_FINAL_COLOR:
        globals.clearColorFinalColor = vec3(cColor.x, cColor.y, cColor.z);
        break;
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_DEPTH:
        globals.clearColorDepth = cColor.x;
        break;
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_NORMALS:
        globals.clearColorNormal = vec3(cColor.x, cColor.y, cColor.z);
        break;
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_OBJECT_PICKING:
        // converting binary value of color.x into uint to avoid losing precision.
        globals.clearColorPicking = reinterpret_cast<const uint&>(cColor.x);
        break;
      default:
        break;
      }
    });
    
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("dxvk_SetDefaultOutput")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_Shutdown(void) try {
    dxvk::ApiRecorder::onShutdown();
    // Clears the frame-boundary callback state.
    dxvk::fork_hooks::shutdownCallbacks();
    {
      std::lock_guard lock { s_mutex };
      s_buffers.clear();
      s_refreshSlots.clear();
      // Updatable meshes hold device buffers, which must go before the device does.
      s_updatableMeshes.clear();
      s_updatableMeshSources.clear();
      s_deformingMeshes.clear();
      s_deformingMeshCount.store(0, std::memory_order_relaxed);
      s_vnextInstances.clear();
      s_conventions = SceneConventions {};
      s_vnextContentMade = false;
    }
    if (s_dxvkDevice) {
      releaseAllHostConfigLayers(s_dxvkDevice.get());
      dxvk::g_dxvkDeviceNative = nullptr;
      auto host = std::move(s_dxvkDevice);
      host->shutdown();
    }
    dxvk::remix_material::clear();

    // Make sure Sentry doesn't keep the process alive when it should be shutting down.
    dxvk::sentry::shutdown();

    dxvk::ApiRecorder::onShutdownDone();
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("Shutdown")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_Present(const remixapi_PresentInfo* info) try {
    REMIX_FORK_RECORD(Present, info);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::Present, 1 }; // rtx.profile.detailedLogging
    auto* host = tryAsDxvk();
    if (!host || !host->presentsThroughApi()) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    // Apply pending creates, updates and auto-instance persistent lights once per frame
    // s_mutex and the device lock are scoped so they are released before host->present below.
    // Holding the device lock across the present inverts the process-wide order: the swapchain calls
    // remixapi_AutoInstancePersistentLights, which takes s_mutex, while any other API
    // thread holds s_mutex and spins on this same device lock. Every other entry point
    // takes s_mutex first and the device lock second; this must match.
    // The drained work is emitted under s_mutex, so another thread's draw of a drained mesh reaches the command
    // stream after its create.
    {
      std::lock_guard lock { s_mutex };
      PendingLightChanges lightChanges = takePendingLightChanges();
      std::vector<PendingMeshCreate> meshCreates;
      meshCreates.swap(s_pendingMeshCreates);
      s_hasPendingMeshCreates.store(false);

      auto devLock = host->LockDevice();
      host->EmitCs([lightChanges = std::move(lightChanges), meshCreates = std::move(meshCreates)](dxvk::DxvkContext* ctx) mutable {
        applyPendingLightChangesOnCs(ctx, lightChanges);

        // Apply any mesh creates not already flushed by remixapi_DrawInstance
        applyPendingMeshCreatesOnCs(ctx, meshCreates);

        ctx->getCommonObjects()->getSceneManager().getLightManager().queueAutoInstancePersistent();
      });

      // Forward any pending screen overlay to the render thread for this frame.
      dxvk::fork_hooks::presentScreenOverlayFlush(host);
    }


    // The endScene callback fires before the native present.
    dxvk::fork_hooks::presentEndSceneDispatch();

    const HWND hwndOverride = info ? info->hwndOverride : nullptr;
    const remixapi_ErrorCode presented = host->present(hwndOverride);
    if (presented != REMIXAPI_ERROR_CODE_SUCCESS) {
      return presented;
    }

    // present callback + s_inFrame reset after successful native present
    dxvk::fork_hooks::presentCallbackDispatch();

    return host->fitToWindow(hwndOverride);
  } REMIXAPI_CATCH("Present")

  bool isVersionCompatible(uint64_t userVersion) {
    constexpr uint64_t compiledVersion = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);

    return remixapi_version::isClientVersionCompatible(userVersion, compiledVersion);
  }
}

namespace dxvk {
  namespace {
    // Copies the mips of an imported view that fit in maxDimension pixels (0 = all) into a
    // Remix-owned image. Returns null when the allocation fails.
    Rc<DxvkImageView> copyImportView(DxvkContext* ctx, const Rc<DxvkImage>& image,
                                     const DxvkImageViewCreateInfo& viewInfo, uint32_t maxDimension,
                                     const char* name, uint32_t* skippedMips) {
      uint32_t skipMips = 0;
      if (maxDimension > 0) {
        while (skipMips + 1 < viewInfo.numLevels) {
          const VkExtent3D extent = image->mipLevelExtent(viewInfo.minLevel + skipMips);
          if (std::max(extent.width, extent.height) <= maxDimension) {
            break;
          }
          ++skipMips;
        }
      }
      *skippedMips = skipMips;

      DxvkImageCreateInfo copyInfo = {};
      copyInfo.type        = VK_IMAGE_TYPE_2D;
      copyInfo.format      = viewInfo.format;
      copyInfo.flags       = 0;
      copyInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
      copyInfo.extent      = image->mipLevelExtent(viewInfo.minLevel + skipMips);
      copyInfo.numLayers   = 1;
      copyInfo.mipLevels   = viewInfo.numLevels - skipMips;
      copyInfo.usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      copyInfo.stages      = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                           | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
      copyInfo.access      = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
      copyInfo.tiling      = VK_IMAGE_TILING_OPTIMAL;
      copyInfo.layout      = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      auto copyImage = ctx->getDevice()->createImage(copyInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
        DxvkMemoryStats::Category::RTXMaterialTexture, name);
      if (copyImage == nullptr) {
        return nullptr;
      }
      DxvkImageViewCreateInfo copyViewInfo = viewInfo;
      copyViewInfo.minLevel = 0;
      copyViewInfo.minLayer = 0;
      copyViewInfo.numLevels = copyInfo.mipLevels;
      auto copyView = ctx->getDevice()->createImageView(copyImage, copyViewInfo);

      for (uint32_t mip = 0; mip < copyInfo.mipLevels; ++mip) {
        const VkImageSubresourceLayers dstLayers = { VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1 };
        const VkImageSubresourceLayers srcLayers = {
          VK_IMAGE_ASPECT_COLOR_BIT, viewInfo.minLevel + skipMips + mip, viewInfo.minLayer, 1 };
        ctx->copyImage(copyImage, dstLayers, VkOffset3D { 0, 0, 0 },
                       image, srcLayers, VkOffset3D { 0, 0, 0 }, copyImage->mipLevelExtent(mip));
      }
      return copyView;
    }

    // Same key, same table index: the surface materials that recorded the index sample the
    // copy from the next bindless update on, and host materials are re-pointed at frame end.
    void replaceImportView(DxvkContext* ctx, uint64_t hash, const Rc<DxvkImageView>& view, HostTextureEncoding encoding) {
      const TextureRef ref(view, hash, hash, encoding);
      ctx->getCommonObjects()->getTextureManager().replaceTexture(ref);
      ctx->getCommonObjects()->getSceneManager().getAssetReplacer()->noteTextureReplaced(ref);
      ctx->getCommonObjects()->getImgui().ReleaseTexture(hash);
      ctx->getCommonObjects()->getImgui().AddTexture(hash, view, 1);
    }
  }

  // CS thread, from vram_budget::processReleasedImports: the game destroyed the D3D11 texture
  // behind an import. Each hash that still names its image moves to a copy of the mips up to
  // rtx.vramBudget.releasedImportMaxSize, so the game's image is freed.
  uint32_t remixHostImportDetachReleased(DxvkContext* ctx, DxvkImage* image) {
    const int maxSize = VramBudget::releasedImportMaxSize();
    auto found = s_importedImageHashes.find(image);
    if (maxSize <= 0 || found == s_importedImageHashes.end()) {
      return 0;
    }
    const std::vector<uint64_t> hashes = std::move(found->second);
    s_importedImageHashes.erase(found);
    s_sharedDefaultImports.erase(image);

    auto& textureManager = ctx->getCommonObjects()->getTextureManager();
    uint32_t detached = 0;
    for (const uint64_t hash : hashes) {
      TextureRef current;
      if (!textureManager.findTextureByUniqueKey(size_t(hash), current)) {
        continue;
      }
      const DxvkImageView* currentView = current.getImageView();
      if (currentView == nullptr || currentView->image().ptr() != image) {
        continue;
      }
      uint32_t skipped = 0;
      Rc<DxvkImageView> copyView = copyImportView(ctx, currentView->image(), currentView->info(),
        uint32_t(maxSize), "Remix imported D3D11 texture (game released it)", &skipped);
      if (copyView == nullptr) {
        continue;
      }
      replaceImportView(ctx, hash, copyView, current.getHostEncoding());
      s_importedImageHashes[copyView->image().ptr()].push_back(hash);
      ++detached;
    }
    return detached;
  }

  // Declared in d3d11_texture.h. CS thread, queued by a D3D11 context just
  // before it writes an image marked by an in-place DEFAULT import.
  void remixHostImportCopyOnWrite(DxvkContext* ctx, const Rc<DxvkImage>& image) {
    auto found = s_sharedDefaultImports.find(image.ptr());
    if (found == s_sharedDefaultImports.end()) {
      return;
    }
    const std::vector<uint64_t> hashes = std::move(found->second);
    s_sharedDefaultImports.erase(found);

    auto& textureManager = ctx->getCommonObjects()->getTextureManager();
    for (const uint64_t hash : hashes) {
      TextureRef current;
      if (!textureManager.findTextureByUniqueKey(size_t(hash), current)) {
        continue;  // destroyed since
      }
      const DxvkImageView* currentView = current.getImageView();
      if (currentView == nullptr || currentView->image().ptr() != image.ptr()) {
        continue;  // already replaced, or the hash now names another image
      }
      // rtx.vramBudget: under device-local pressure the copy keeps fewer top mips.
      uint32_t skipMips = 0;
      Rc<DxvkImageView> copyView = copyImportView(ctx, image, currentView->info(), vram_budget::importDimensionCap(),
        "Remix imported D3D11 texture (copy on write)", &skipMips);
      if (copyView == nullptr) {
        Logger::err(str::format("[HostImport] copy-on-write allocation failed for 0x", std::hex, hash,
                                "; the texture keeps sampling the rewritten image"));
        continue;
      }
      const VkDeviceSize copyBytes = copyView->image()->memSize();
      if (skipMips > 0) {
        vram_budget::noteImportCapped(copyBytes * ((uint64_t(1) << (2 * std::min(skipMips, 8u))) - 1));
      }
      replaceImportView(ctx, hash, copyView, current.getHostEncoding());
      s_importedImageHashes[copyView->image().ptr()].push_back(hash);

      s_hostImportStats.copiedOnWrite += 1;
      s_hostImportStats.copiedOnWriteBytes += copyBytes;
    }
  }

  // CS thread. Adds the number of texture hashes host imports have registered on each image.
  void remixHostImportCountImages(std::unordered_map<const DxvkImage*, uint32_t>& counts) {
    for (const auto& [image, hashes] : s_importedImageHashes) {
      counts[image] += uint32_t(hashes.size());
    }
  }

  namespace {
    // Gives the allocation trace the API's image holders.
    const bool s_allocationTraceHolders = [] {
      AllocationTrace::setHostImportCounter(&remixHostImportCountImages);
      return true;
    }();
  }

  // CS thread. A destroyed texture no longer needs copying when its image is written.
  void remixHostImportForgetShared(uint64_t hash, const DxvkImage* image) {
    auto imported = s_importedImageHashes.find(image);
    if (imported != s_importedImageHashes.end()) {
      auto& hashes = imported->second;
      hashes.erase(std::remove(hashes.begin(), hashes.end(), hash), hashes.end());
      if (hashes.empty()) {
        s_importedImageHashes.erase(imported);
      }
    }
    auto found = s_sharedDefaultImports.find(image);
    if (found == s_sharedDefaultImports.end()) {
      return;
    }
    auto& hashes = found->second;
    hashes.erase(std::remove(hashes.begin(), hashes.end(), hash), hashes.end());
    if (hashes.empty()) {
      s_sharedDefaultImports.erase(found);
    }
  }

  namespace {
    // CS thread. Registers an imported view under hash, or -- when hash is
    // already live and in-place replacement is on (always for
    // remixapi_ReplaceD3D11TextureEx) -- re-points that entry at the new view:
    // same unique key, same texture-table index, so every surface material that
    // recorded the index samples the new image from the next bindless update on,
    // with no material, mesh or BLAS rebuilt. The old view leaves the table
    // here; the bindless table still holds it until its slot is rewritten, and
    // either per-frame tracking or rtx.trackBindlessResourcesOnChange hands it
    // to a command list, so the old image is freed only after every submission
    // that could read it has retired. API materials hold their own TextureRef;
    // AssetReplacer::applyTextureRefreshes re-points it at the new view at the
    // end of the frame, so materials do not keep the old image alive.
    void registerImportedView(dxvk::DxvkContext* ctx, const dxvk::Rc<dxvk::DxvkImageView>& view,
                              uint64_t hash, dxvk::HostTextureEncoding hostEncoding,
                              bool shareDefault, bool replaceOnly) {
      auto& textureManager = ctx->getCommonObjects()->getTextureManager();
      auto& imgui = ctx->getCommonObjects()->getImgui();
      const bool inPlace = replaceOnly || dxvk::RtxOptions::HostImport::enableInPlaceTextureReplace();
      dxvk::TextureRef current;
      const bool live = inPlace && textureManager.findTextureByUniqueKey(size_t(hash), current) &&
                        current.getImageHash() == hash;
      if (live) {
        // Before the new registration below: old and new may be one image.
        if (const dxvk::DxvkImageView* currentView = current.getImageView()) {
          dxvk::remixHostImportForgetShared(hash, currentView->image().ptr());
        }
      } else if (replaceOnly) {
        // Destroyed before the replace reached this thread: do not resurrect it.
        s_hostImportStats.replaceDropped += 1;
        return;
      }
      if (shareDefault) {
        s_sharedDefaultImports[view->image().ptr()].push_back(hash);
      }
      s_importedImageHashes[view->image().ptr()].push_back(hash);
      dxvk::vram_budget::setReleasedImportHandler(&dxvk::remixHostImportDetachReleased);
      auto ref = dxvk::TextureRef(view, hash, hash, hostEncoding);
      if (live) {
        textureManager.replaceTexture(ref);
        ctx->getCommonObjects()->getSceneManager().getAssetReplacer()->noteTextureReplaced(ref);
        imgui.ReleaseTexture(hash);
        s_hostImportStats.replaced += 1;
      } else {
        uint32_t index;
        textureManager.addTexture(ref, 0, false, index);
      }
      imgui.AddTexture(hash, view, 1);
    }
  }
}

namespace {
  // ---- Retained instances: batched creation ------------------------------------------------------
  // Batched handles are counted from a base that the single-create counter (from 1) never reaches,
  // so the two never hand out the same handle.
  std::atomic<uint64_t> s_lastBatchedRetainedHandle { uint64_t(1) << 48 };

  bool retainedInfoValid(const remixapi_InstanceInfo& info) {
    return info.sType == REMIXAPI_STRUCT_TYPE_INSTANCE_INFO && info.mesh != nullptr;
  }

  // ---- Scene interface: lock-free transport of retained commands --------------------------------------------------
  // Retained commands go into the scene's MPSC queue without s_mutex or a command-stream lambda. DrawRetainedInstances
  // queues the frame marker and one lambda that drains the queue.
  // A batch applies at the first drain emitted after it (SceneCommandQueue::issued), so its meshes, created
  // earlier on the command stream, are registered by then.
  void pushSceneCommands(dxvk::RemixApiDevice* remixDevice, std::vector<dxvk::scene::SceneCommand>&& commands) {
    auto batch = std::make_unique<dxvk::scene::SceneCommandBatch>();
    batch->commands = std::move(commands);
    remixDevice->GetDXVKDevice()->getCommon()->getSceneManager().retainedScene().queue().push(std::move(batch));
  }

  dxvk::scene::SceneCommand sceneDescribe(dxvk::scene::SceneCommand::Type type, uint64_t handle,
                                          dxvk::frontend::PreparedInstance&& instance) {
    dxvk::scene::SceneCommand command;
    command.type = type;
    command.handle = handle;
    command.instance = std::move(instance);
    return command;
  }

  // CreateRetainedInstances: all converted first, then one queue push.
  // Nothing is created unless every description is valid.
  remixapi_ErrorCode createRetainedInstances(const remixapi_InstanceInfo* infos, uint32_t count, uint64_t* outHandles) {
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!infos || !outHandles) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (!retainedInfoValid(infos[i])) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const dxvk::SceneInput unreadable = checkInstanceInfo(infos[i]);
      if (unreadable != dxvk::SceneInput::Count) {
        countInput(unreadable);
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    for (uint32_t i = 0; i < count; ++i) {
      s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_RETAINED_INSTANCE, infos[i].pNext);
    }
    // A batched CreateMesh must be registered before an instance names it.
    flushPendingMeshes(remixDevice);
    std::vector<dxvk::frontend::PreparedInstance> states(count);
    for (uint32_t i = 0; i < count; ++i) {
      states[i] = convert::toPreparedInstance(infos[i]);
      if (!states[i]) {
        countInput(states[i].input());
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    const uint64_t firstHandle = s_lastBatchedRetainedHandle.fetch_add(count, std::memory_order_relaxed) + 1;
    std::vector<dxvk::scene::SceneCommand> commands;
    commands.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      commands.push_back(sceneDescribe(dxvk::scene::SceneCommand::Type::Create, firstHandle + i, std::move(states[i])));
    }
    pushSceneCommands(remixDevice, std::move(commands));
    for (uint32_t i = 0; i < count; ++i) {
      outHandles[i] = firstHandle + i;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }
}

namespace {
  // ---- Meshes from buffers (remixapi_CreateMeshFromBuffers) -----------------------------------------------------------
  // docs/RemixApi.md, "Meshes from buffers". The calling thread checks the description, resolves its buffers and
  // allocates every runtime buffer. The command stream copies the ranges the submeshes read and decodes them on the
  // GPU into the interleaved layout that CreateMesh meshes have, so the backend treats both kinds alike.
  // An updatable mesh keeps its copies and its sources, and the command stream reads them again (rereadBufferMesh).

  // The attributes the backend keeps, in RasterGeometry order.
  enum class BufferMeshSlot : uint32_t { Position, Normal, Texcoord, Color0, BlendWeights, BlendIndices, Count };

  // The most bones a vertex of a buffer mesh has: the skin decode keeps three weights and one word of indices.
  constexpr uint32_t kBufferMeshMaxBones = 4;

  bool bufferMeshSlot(uint32_t semantic, BufferMeshSlot& out) {
    switch (semantic) {
    case REMIXAPI_VERTEX_SEMANTIC_POSITION:      out = BufferMeshSlot::Position;     return true;
    case REMIXAPI_VERTEX_SEMANTIC_NORMAL:        out = BufferMeshSlot::Normal;       return true;
    case REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0:     out = BufferMeshSlot::Texcoord;     return true;
    case REMIXAPI_VERTEX_SEMANTIC_COLOR0:        out = BufferMeshSlot::Color0;       return true;
    case REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS: out = BufferMeshSlot::BlendWeights; return true;
    case REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES: out = BufferMeshSlot::BlendIndices; return true;
    default: return false;
    }
  }

  // Weights are unsigned, so the SNORM formats of the exact decode are not among them.
  bool blendWeightFormat(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32B32_SFLOAT:
    case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R16G16B16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16B16A16_UNORM:
      return true;
    default:
      return false;
    }
  }

  // Returns true when the decode reads the VkFormat value for the semantic.
  bool bufferMeshDecodes(uint32_t semantic, uint32_t format) {
    BufferMeshSlot slot = BufferMeshSlot::Count;
    if (!bufferMeshSlot(semantic, slot)) {
      return false;
    }
    switch (slot) {
    case BufferMeshSlot::BlendWeights:
      return blendWeightFormat(VkFormat(format));
    case BufferMeshSlot::BlendIndices:
      return dxvk::RtxGeometryUtils::skinIndexComponents(VkFormat(format)) != 0;
    case BufferMeshSlot::Texcoord:
      return dxvk::RtxGeometryUtils::exactDecodeComponents(VkFormat(format)) >= 2;
    default:
      return dxvk::RtxGeometryUtils::exactDecodeComponents(VkFormat(format)) >= 3;
    }
  }

  // Returns true when CreateMeshFromBuffers decodes the VkFormat value for the semantic.
  // The bridge client answers QueryFormatSupport from the shared table, so a format is accepted only when the table
  // and the decode agree. A disagreement is logged once.
  bool bufferMeshFormatSupported(uint32_t semantic, uint32_t format) {
    const bool decodes = bufferMeshDecodes(semantic, format);
    const bool listed = remixapi_discovery::vertexFormatSupported(semantic, format);
    if (decodes != listed) {
      static std::atomic<bool> s_warned { false };
      if (!s_warned.exchange(true)) {
        dxvk::Logger::err(dxvk::str::format("[RemixApi] The format table of util_remix_api_discovery.h disagrees with the "
                                            "buffer mesh decode for semantic ", semantic, " and format ", format, "."));
      }
    }
    return decodes && listed;
  }

  // A range of a host buffer that the command stream copies into a runtime buffer of its own.
  struct BufferMeshCopy {
    dxvk::Rc<dxvk::DxvkBuffer> source;
    VkDeviceSize sourceOffset = 0;
    VkDeviceSize size = 0;
    dxvk::Rc<dxvk::DxvkBuffer> copy;
    // The first vertex (streams) or index (indices) the copy starts at.
    uint32_t first = 0;
  };

  struct BufferMeshAttribute {
    bool defined = false;
    uint32_t stream = 0;
    uint32_t offset = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
  };

  struct BufferMeshSurface {
    remixapi_SubmeshDesc desc {};
    // The decoded vertices (RtxGeometryUtils::interleaveGeometry) and the triangle list.
    dxvk::Rc<dxvk::DxvkBuffer> vertices;
    dxvk::Rc<dxvk::DxvkBuffer> indices;
    VkIndexType indexType = VK_INDEX_TYPE_UINT32;
    // The decoded weights and indices of a skinned mesh (RtxGeometryUtils::decodeSkin).
    dxvk::Rc<dxvk::DxvkBuffer> skin;
  };

  struct BufferMesh {
    remixapi_MeshHandle handle = nullptr;
    BufferMeshAttribute attributes[uint32_t(BufferMeshSlot::Count)];
    dxvk::RtxGeometryUtils::VertexDecode decode;
    std::vector<uint32_t> strides;
    // The bytes past the start of a vertex that the attributes of each stream read.
    std::vector<uint32_t> readEnd;
    // One copy per stream. A stream no attribute reads keeps an empty copy.
    std::vector<BufferMeshCopy> streams;
    bool indexed = false;
    VkIndexType indexType = VK_INDEX_TYPE_UINT32;
    BufferMeshCopy indices;
    VkFrontFace frontFace = VK_FRONT_FACE_CLOCKWISE;
    // UpdateMeshFromBuffers may read the mesh again (REMIXAPI_MESH_FLAG_UPDATABLE or _DEFORMING).
    bool updatable = false;
    bool deforming = false;
    // The bones per vertex of a skinned mesh, or 0.
    uint32_t bonesPerVertex = 0;
    // INTERLEAVE_DECODE_SWIZZLE_POSITION for the weights and _COLOR0 for the indices.
    uint32_t skinSwizzles = 0;
    std::vector<BufferMeshSurface> surfaces;

    // Command stream only: the frame of the last read, and the surfaces the asset replacer holds for the mesh.
    uint32_t lastReadFrame = UINT32_MAX;
    std::vector<dxvk::RasterGeometry> geometry;
  };

  constexpr VkBufferUsageFlags kBufferMeshUsage =
    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

  dxvk::Rc<dxvk::DxvkBuffer> createApiBuffer(dxvk::DxvkDevice& device, VkDeviceSize size, VkBufferUsageFlags extraUsage,
                                             VkMemoryPropertyFlags memory, const char* name) {
    dxvk::DxvkBufferCreateInfo info {};
    info.usage = kBufferMeshUsage | extraUsage;
    info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                  VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
    info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                  VK_ACCESS_SHADER_WRITE_BIT;
    info.size = dxvk::align(size, dxvk::CACHE_LINE_SIZE);
    return device.createBuffer(info, memory, dxvk::DxvkMemoryStats::Category::RTXBuffer, name);
  }

  bool finite3(const remixapi_Float3D& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
  }

  // Resolves a range against the live buffers. Takes s_mutex.
  remixapi_ErrorCode resolveRange(const remixapi_BufferRange& range, BufferMeshCopy& out, dxvk::SceneInput& reason) {
    std::lock_guard lock { s_mutex };
    const auto found = s_buffers.find(range.buffer);
    if (found == s_buffers.end()) {
      reason = dxvk::SceneInput::UnknownBuffer;
      return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
    }
    const VkDeviceSize bufferSize = found->second.size;
    if (range.offset > bufferSize) {
      reason = dxvk::SceneInput::BufferRange;
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const VkDeviceSize size = range.size != 0 ? range.size : bufferSize - range.offset;
    if (size > bufferSize - range.offset) {
      reason = dxvk::SceneInput::BufferRange;
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    out.source = found->second.buffer;
    out.sourceOffset = range.offset;
    out.size = size;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // Returns the D3D9 buffers among the live buffers that a description's ranges name, each once. The caller holds s_mutex.
  std::vector<std::shared_ptr<dxvk::RemixApiBufferSource>> meshSources(const remixapi_MeshDescInfo& info) {
    std::vector<std::shared_ptr<dxvk::RemixApiBufferSource>> sources;
    const auto add = [&sources](remixapi_BufferId id) {
      const auto found = s_buffers.find(id);
      if (found == s_buffers.end() || found->second.hostSource == nullptr) {
        return;
      }
      if (std::find(sources.begin(), sources.end(), found->second.hostSource) == sources.end()) {
        sources.push_back(found->second.hostSource);
      }
    };
    for (uint32_t i = 0; i < info.streams_count; ++i) {
      add(info.streams_values[i].range.buffer);
    }
    if (info.indices.range.buffer != 0) {
      add(info.indices.range.buffer);
    }
    return sources;
  }

  // Checks a description and fills mesh with everything but the runtime buffers.
  // Sets reason to the [SceneInput] reason of a rejection.
  // The declared conventions set the default front face and the origin of the texture coordinates.
  remixapi_ErrorCode checkBufferMesh(const remixapi_MeshDescInfo& info, const SceneConventions& conventions, BufferMesh& mesh,
                                     dxvk::SceneInput& reason) {
    reason = dxvk::SceneInput::Data;
    constexpr uint32_t kFrontFaceFlags = REMIXAPI_MESH_FLAG_FRONT_FACE_CCW | REMIXAPI_MESH_FLAG_FRONT_FACE_CW;
    constexpr uint32_t kKnownFlags = kFrontFaceFlags | REMIXAPI_MESH_FLAG_DEFORMING | REMIXAPI_MESH_FLAG_UPDATABLE |
                                     REMIXAPI_VNEXT_FLAG_STRICT_CHAIN;
    if ((info.flags & ~kKnownFlags) != 0 || (info.flags & kFrontFaceFlags) == kFrontFaceFlags || info._reserved != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    constexpr uint32_t kMaxStreams = 16;
    constexpr uint32_t kMaxAttributes = 16;
    if (!info.streams_values || info.streams_count == 0 || info.streams_count > kMaxStreams ||
        !info.attributes_values || info.attributes_count == 0 || info.attributes_count > kMaxAttributes ||
        !info.submeshes_values || info.submeshes_count == 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if ((info.flags & REMIXAPI_MESH_FLAG_FRONT_FACE_CCW) != 0) {
      mesh.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    } else if ((info.flags & REMIXAPI_MESH_FLAG_FRONT_FACE_CW) != 0) {
      mesh.frontFace = VK_FRONT_FACE_CLOCKWISE;
    } else {
      mesh.frontFace = conventions.frontFace;
    }
    mesh.deforming = (info.flags & REMIXAPI_MESH_FLAG_DEFORMING) != 0;
    mesh.updatable = mesh.deforming || (info.flags & REMIXAPI_MESH_FLAG_UPDATABLE) != 0;

    mesh.readEnd.assign(info.streams_count, 0);
    uint32_t weightComponents = 0;
    bool impliedLastWeight = false;
    for (uint32_t i = 0; i < info.attributes_count; ++i) {
      const remixapi_VertexAttribute& a = info.attributes_values[i];
      if (a.stream >= info.streams_count || a._reserved != 0) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      BufferMeshSlot slot = BufferMeshSlot::Count;
      const bool known = bufferMeshSlot(a.semantic, slot);
      const uint32_t allowedDecode = slot == BufferMeshSlot::BlendWeights
        ? REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA | REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT
        : REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA;
      if (!known || !bufferMeshFormatSupported(a.semantic, a.format) || (a.decode & ~allowedDecode) != 0 || a.offset % 4 != 0) {
        reason = dxvk::SceneInput::Format;
        return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT;
      }
      BufferMeshAttribute& out = mesh.attributes[uint32_t(slot)];
      if (out.defined) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const bool zeroScale = a.scale[0] == 0.f && a.scale[1] == 0.f && a.scale[2] == 0.f && a.scale[3] == 0.f;
      float scale[4];
      for (uint32_t c = 0; c < 4; ++c) {
        scale[c] = zeroScale ? 1.f : a.scale[c];
        if (!std::isfinite(scale[c]) || !std::isfinite(a.bias[c])) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
      }
      if (slot == BufferMeshSlot::Color0 || slot == BufferMeshSlot::BlendWeights || slot == BufferMeshSlot::BlendIndices) {
        // Colors are packed to 8 bits per channel, and the skin decode reads weights and indices as they are.
        for (uint32_t c = 0; c < 4; ++c) {
          if (scale[c] != 1.f || a.bias[c] != 0.f) {
            reason = dxvk::SceneInput::Format;
            return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT;
          }
        }
      }
      out.defined = true;
      out.stream = a.stream;
      out.offset = a.offset;
      out.format = VkFormat(a.format);
      const bool swizzle = (a.decode & REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA) != 0;
      uint32_t readBytes = dxvk::RtxGeometryUtils::exactDecodeReadBytes(out.format);
      switch (slot) {
      case BufferMeshSlot::Position:
        std::copy(scale, scale + 3, mesh.decode.positionScale);
        std::copy(a.bias, a.bias + 3, mesh.decode.positionBias);
        mesh.decode.swizzles |= swizzle ? INTERLEAVE_DECODE_SWIZZLE_POSITION : 0u;
        break;
      case BufferMeshSlot::Normal:
        std::copy(scale, scale + 3, mesh.decode.normalScale);
        std::copy(a.bias, a.bias + 3, mesh.decode.normalBias);
        mesh.decode.swizzles |= swizzle ? INTERLEAVE_DECODE_SWIZZLE_NORMAL : 0u;
        break;
      case BufferMeshSlot::Texcoord:
        std::copy(scale, scale + 2, mesh.decode.texcoordScale);
        std::copy(a.bias, a.bias + 2, mesh.decode.texcoordBias);
        if (conventions.uvBottomLeft) {
          // v becomes 1 - (v * scale + bias).
          mesh.decode.texcoordScale[1] = -scale[1];
          mesh.decode.texcoordBias[1] = 1.f - a.bias[1];
        }
        mesh.decode.swizzles |= swizzle ? INTERLEAVE_DECODE_SWIZZLE_TEXCOORD : 0u;
        break;
      case BufferMeshSlot::Color0:
        mesh.decode.swizzles |= swizzle ? INTERLEAVE_DECODE_SWIZZLE_COLOR0 : 0u;
        break;
      case BufferMeshSlot::BlendWeights:
        weightComponents = dxvk::RtxGeometryUtils::exactDecodeComponents(out.format);
        impliedLastWeight = (a.decode & REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT) != 0;
        mesh.skinSwizzles |= swizzle ? INTERLEAVE_DECODE_SWIZZLE_POSITION : 0u;
        break;
      default:
        readBytes = dxvk::RtxGeometryUtils::skinIndexReadBytes(out.format);
        mesh.skinSwizzles |= swizzle ? INTERLEAVE_DECODE_SWIZZLE_COLOR0 : 0u;
        break;
      }
      mesh.readEnd[a.stream] = std::max(mesh.readEnd[a.stream], a.offset + readBytes);
    }
    if (!mesh.attributes[uint32_t(BufferMeshSlot::Position)].defined) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // Skinning: the weights set the bones per vertex, and the indices must name that many. gpu_skinning also writes
    // the normals, so a skinned mesh needs them.
    const bool hasWeights = mesh.attributes[uint32_t(BufferMeshSlot::BlendWeights)].defined;
    const bool hasIndices = mesh.attributes[uint32_t(BufferMeshSlot::BlendIndices)].defined;
    if (hasWeights || hasIndices) {
      mesh.bonesPerVertex = weightComponents + (impliedLastWeight ? 1u : 0u);
      const uint32_t indexComponents = hasIndices
        ? dxvk::RtxGeometryUtils::skinIndexComponents(mesh.attributes[uint32_t(BufferMeshSlot::BlendIndices)].format)
        : kBufferMeshMaxBones;
      if (!hasWeights || !mesh.attributes[uint32_t(BufferMeshSlot::Normal)].defined ||
          mesh.bonesPerVertex > kBufferMeshMaxBones || indexComponents < mesh.bonesPerVertex) {
        reason = dxvk::SceneInput::Format;
        return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT;
      }
    }

    mesh.strides.assign(info.streams_count, 0);
    mesh.streams.resize(info.streams_count);
    for (uint32_t s = 0; s < info.streams_count; ++s) {
      if (mesh.readEnd[s] == 0) {
        continue;
      }
      const remixapi_VertexStream& stream = info.streams_values[s];
      if (stream._reserved != 0) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      if (stream.stride == 0 || stream.stride % 4 != 0) {
        reason = dxvk::SceneInput::Format;
        return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT;
      }
      mesh.strides[s] = stream.stride;
      const remixapi_ErrorCode status = resolveRange(stream.range, mesh.streams[s], reason);
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        return status;
      }
    }

    if (info.indices.topology != uint32_t(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    mesh.indexed = info.indices.range.buffer != 0;
    uint64_t indexCapacity = 0;
    if (mesh.indexed) {
      if (info.indices.indexType != uint32_t(VK_INDEX_TYPE_UINT16) && info.indices.indexType != uint32_t(VK_INDEX_TYPE_UINT32)) {
        reason = dxvk::SceneInput::Format;
        return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT;
      }
      mesh.indexType = VkIndexType(info.indices.indexType);
      const remixapi_ErrorCode status = resolveRange(info.indices.range, mesh.indices, reason);
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        return status;
      }
      indexCapacity = mesh.indices.size / (mesh.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4);
    }

    // The first and the end of the vertices (per stream) and of the indices the submeshes read.
    uint64_t firstVertex = UINT64_MAX;
    std::vector<uint64_t> streamEnd(info.streams_count, 0);
    uint64_t firstIndex = UINT64_MAX;
    uint64_t indexEnd = 0;
    reason = dxvk::SceneInput::Data;
    for (uint32_t i = 0; i < info.submeshes_count; ++i) {
      const remixapi_SubmeshDesc& d = info.submeshes_values[i];
      if (d.flags != 0 || d.vertexCount == 0 || !finite3(d.boundsMin) || !finite3(d.boundsMax) ||
          d.boundsMin.x > d.boundsMax.x || d.boundsMin.y > d.boundsMax.y || d.boundsMin.z > d.boundsMax.z) {
        reason = dxvk::SceneInput::Data;
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      if (mesh.indexed) {
        if (d.indexCount == 0 || d.indexCount % 3 != 0 || d.baseVertex < 0 || uint32_t(d.baseVertex) > d.firstVertex) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        if (uint64_t(d.firstIndex) + d.indexCount > indexCapacity) {
          reason = dxvk::SceneInput::BufferRange;
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        firstIndex = std::min<uint64_t>(firstIndex, d.firstIndex);
        indexEnd = std::max<uint64_t>(indexEnd, uint64_t(d.firstIndex) + d.indexCount);
      } else if (d.firstIndex != 0 || d.indexCount != 0 || d.baseVertex != 0 || d.vertexCount % 3 != 0) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      // The last vertex ends at first + stride * (n - 1) + offset + size, as docs/frontend-conformance.md states it.
      const uint64_t lastVertex = uint64_t(d.firstVertex) + d.vertexCount - 1;
      for (uint32_t s = 0; s < info.streams_count; ++s) {
        if (mesh.readEnd[s] == 0) {
          continue;
        }
        const uint64_t end = lastVertex * mesh.strides[s] + mesh.readEnd[s];
        if (end > mesh.streams[s].size) {
          reason = dxvk::SceneInput::BufferRange;
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        streamEnd[s] = std::max(streamEnd[s], end);
      }
      firstVertex = std::min<uint64_t>(firstVertex, d.firstVertex);
      BufferMeshSurface surface;
      surface.desc = d;
      mesh.surfaces.push_back(std::move(surface));
    }

    // Each copy covers only what the submeshes read.
    for (uint32_t s = 0; s < info.streams_count; ++s) {
      if (mesh.readEnd[s] == 0) {
        continue;
      }
      BufferMeshCopy& copy = mesh.streams[s];
      const VkDeviceSize start = firstVertex * mesh.strides[s];
      copy.sourceOffset += start;
      copy.size = streamEnd[s] - start;
      copy.first = uint32_t(firstVertex);
    }
    if (mesh.indexed) {
      const VkDeviceSize indexBytes = mesh.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4;
      mesh.indices.sourceOffset += firstIndex * indexBytes;
      mesh.indices.size = (indexEnd - firstIndex) * indexBytes;
      mesh.indices.first = uint32_t(firstIndex);
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // The interleaved stride RtxGeometryUtils::computeOptimalVertexStride gives the decoded vertices.
  uint32_t bufferMeshVertexStride(const BufferMesh& mesh) {
    uint32_t stride = 3 * sizeof(float);
    if (mesh.attributes[uint32_t(BufferMeshSlot::Normal)].defined) {
      stride += 3 * sizeof(float);
    }
    if (mesh.attributes[uint32_t(BufferMeshSlot::Texcoord)].defined) {
      stride += 2 * sizeof(float);
    }
    if (mesh.attributes[uint32_t(BufferMeshSlot::Color0)].defined) {
      stride += sizeof(uint32_t);
    }
    return stride;
  }

  // Allocates the copies and the decoded buffers. Throws a DxvkError when an allocation fails.
  void allocateBufferMesh(dxvk::DxvkDevice& device, BufferMesh& mesh) {
    for (BufferMeshCopy& copy : mesh.streams) {
      if (copy.source != nullptr) {
        copy.copy = createApiBuffer(device, copy.size, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "Remix API buffer mesh copy");
      }
    }
    if (mesh.indexed) {
      mesh.indices.copy = createApiBuffer(device, mesh.indices.size, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                          "Remix API buffer mesh copy");
    }
    // rtx.hostImport.deviceLocalStaticMeshes: the decoded buffers are built in the layout a BlasEntry uses in place,
    // which takes 32-bit indices. A BlasEntry keeps an aliased buffer as its previous positions, so a mesh whose
    // vertices change is never aliased.
    const bool aliasable = dxvk::RtxOptions::HostImport::deviceLocalStaticMeshes() && !mesh.updatable && mesh.bonesPerVertex == 0;
    const VkBufferUsageFlags extraUsage = aliasable ? dxvk::kAliasableGeometryUsage : 0;
    const uint32_t vertexStride = bufferMeshVertexStride(mesh);
    for (BufferMeshSurface& surface : mesh.surfaces) {
      const uint32_t vertexCount = surface.desc.vertexCount;
      const uint32_t indexCount = mesh.indexed ? surface.desc.indexCount : vertexCount;
      surface.indexType = aliasable ? VK_INDEX_TYPE_UINT32 : dxvk::RtxGeometryUtils::getOptimalIndexFormat(vertexCount);
      const VkDeviceSize indexBytes = surface.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4;
      surface.vertices = createApiBuffer(device, VkDeviceSize(vertexStride) * vertexCount, extraUsage,
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "Remix API buffer mesh vertices");
      surface.indices = createApiBuffer(device, indexBytes * indexCount, extraUsage,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "Remix API buffer mesh indices");
      if (mesh.bonesPerVertex != 0) {
        surface.skin = createApiBuffer(device, VkDeviceSize(INTERLEAVE_SKIN_STRIDE) * vertexCount, 0,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "Remix API buffer mesh skin");
      }
    }
  }

  // Records the decode of one submesh's vertices, and of its weights and indices when the mesh is skinned.
  // Returns the layout of the decoded vertices. Runs on the CS thread.
  dxvk::RtxGeometryUtils::InterleavedGeometryDescriptor decodeBufferMeshSurface(const dxvk::Rc<dxvk::DxvkContext>& context,
                                                                               const BufferMesh& mesh,
                                                                               const BufferMeshSurface& surface) {
    dxvk::RtxGeometryUtils& utils = context->getCommonObjects()->metaGeometryUtils();
    const remixapi_SubmeshDesc& d = surface.desc;

    // The submesh's vertices, read from the copies from its first vertex on.
    const auto source = [&](BufferMeshSlot slot) {
      const BufferMeshAttribute& a = mesh.attributes[uint32_t(slot)];
      if (!a.defined) {
        return dxvk::RasterBuffer();
      }
      const BufferMeshCopy& copy = mesh.streams[a.stream];
      const uint32_t stride = mesh.strides[a.stream];
      const uint32_t offset = (d.firstVertex - copy.first) * stride + a.offset;
      return dxvk::RasterBuffer(dxvk::DxvkBufferSlice(copy.copy), offset, stride, a.format);
    };
    dxvk::RasterGeometry input;
    input.vertexCount = d.vertexCount;
    input.positionBuffer = source(BufferMeshSlot::Position);
    input.normalBuffer = source(BufferMeshSlot::Normal);
    input.texcoordBuffer = source(BufferMeshSlot::Texcoord);
    input.color0Buffer = source(BufferMeshSlot::Color0);
    dxvk::RtxGeometryUtils::InterleavedGeometryDescriptor interleaved;
    interleaved.buffer = surface.vertices;
    utils.interleaveGeometry(context, input, interleaved, false, &mesh.decode);

    if (mesh.bonesPerVertex != 0) {
      const dxvk::RasterBuffer weights = source(BufferMeshSlot::BlendWeights);
      const dxvk::RasterBuffer indices = source(BufferMeshSlot::BlendIndices);
      utils.decodeSkin(context, weights, indices.defined() ? &indices : nullptr, d.vertexCount, mesh.skinSwizzles, surface.skin);
    }
    return interleaved;
  }

  // The surface the backend draws for a decoded submesh, with new geometry hashes.
  dxvk::RasterGeometry bufferMeshGeometry(const BufferMesh& mesh, const BufferMeshSurface& surface,
                                          const dxvk::RtxGeometryUtils::InterleavedGeometryDescriptor& interleaved) {
    const remixapi_SubmeshDesc& d = surface.desc;
    dxvk::RasterGeometry dst;
    dst.externalMaterial = reinterpret_cast<remixapi_MaterialHandle>(d.material);
    dst.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    dst.cullMode = VK_CULL_MODE_NONE;  // The instance sets it at draw time.
    dst.frontFace = mesh.frontFace;
    dst.vertexCount = d.vertexCount;
    dst.indexCount = mesh.indexed ? d.indexCount : d.vertexCount;
    const dxvk::DxvkBufferSlice vertexSlice(surface.vertices);
    dst.positionBuffer = dxvk::RasterBuffer(vertexSlice, interleaved.positionOffset, interleaved.stride, VK_FORMAT_R32G32B32_SFLOAT);
    if (interleaved.hasNormals) {
      dst.normalBuffer = dxvk::RasterBuffer(vertexSlice, interleaved.normalOffset, interleaved.stride, VK_FORMAT_R32G32B32_SFLOAT);
    }
    if (interleaved.hasTexcoord) {
      dst.texcoordBuffer = dxvk::RasterBuffer(vertexSlice, interleaved.texcoordOffset, interleaved.stride, VK_FORMAT_R32G32_SFLOAT);
    }
    if (interleaved.hasColor0) {
      dst.color0Buffer = dxvk::RasterBuffer(vertexSlice, interleaved.color0Offset, interleaved.stride, VK_FORMAT_B8G8R8A8_UNORM);
    }
    dst.indexBuffer = dxvk::RasterBuffer(dxvk::DxvkBufferSlice(surface.indices), 0,
                                         surface.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4, surface.indexType);
    if (mesh.bonesPerVertex != 0) {
      // The layout of RtxGeometryUtils::decodeSkin, which gpu_skinning reads as it reads CreateMesh's skinning buffers.
      const dxvk::DxvkBufferSlice skinSlice(surface.skin);
      dst.numBonesPerVertex = mesh.bonesPerVertex;
      dst.blendWeightBuffer = dxvk::RasterBuffer(skinSlice, 0, INTERLEAVE_SKIN_STRIDE, VK_FORMAT_R32_SFLOAT);
      if (mesh.attributes[uint32_t(BufferMeshSlot::BlendIndices)].defined) {
        dst.blendIndicesBuffer = dxvk::RasterBuffer(skinSlice, INTERLEAVE_SKIN_INDICES_OFFSET, INTERLEAVE_SKIN_STRIDE,
                                                    VK_FORMAT_R8G8B8A8_USCALED);
      }
    }
    dst.boundingBox.minPos = dxvk::Vector3(d.boundsMin.x, d.boundsMin.y, d.boundsMin.z);
    dst.boundingBox.maxPos = dxvk::Vector3(d.boundsMax.x, d.boundsMax.y, d.boundsMax.z);
    // See the comments in UsdMod::Impl::processMesh, rtx_mod_usd.cpp.
    dst.hashes[dxvk::HashComponents::Indices] = dst.hashes[dxvk::HashComponents::VertexPosition] = hack_getNextGeomHash();
    dst.hashes[dxvk::HashComponents::VertexTexcoord] = hack_getNextGeomHash();
    dst.hashes[dxvk::HashComponents::GeometryDescriptor] = hack_getNextGeomHash();
    dst.hashes[dxvk::HashComponents::VertexLayout] = hack_getNextGeomHash();
    dst.hashes.precombine();
    return dst;
  }

  // Records the copies and the decode, then registers the mesh. Runs on the CS thread.
  void buildBufferMesh(dxvk::DxvkContext* ctx, BufferMesh& mesh) {
    const dxvk::Rc<dxvk::DxvkContext> context(ctx);
    for (const BufferMeshCopy& copy : mesh.streams) {
      if (copy.copy != nullptr) {
        ctx->copyBuffer(copy.copy, 0, copy.source, copy.sourceOffset, copy.size);
      }
    }
    if (mesh.indexed) {
      ctx->copyBuffer(mesh.indices.copy, 0, mesh.indices.source, mesh.indices.sourceOffset, mesh.indices.size);
    }

    dxvk::RtxGeometryUtils& utils = ctx->getCommonObjects()->metaGeometryUtils();
    const uint32_t indexBytes = mesh.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4;
    std::vector<dxvk::RasterGeometry> surfaces;
    surfaces.reserve(mesh.surfaces.size());
    for (const BufferMeshSurface& surface : mesh.surfaces) {
      const remixapi_SubmeshDesc& d = surface.desc;
      const dxvk::RtxGeometryUtils::InterleavedGeometryDescriptor interleaved = decodeBufferMeshSurface(context, mesh, surface);

      // The triangle list, rebased to the first vertex. Indices outside the submesh's vertices collapse.
      GenTriListArgs args {};
      args.useIndexBuffer = mesh.indexed ? 1 : 0;
      args.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      args.firstIndex = mesh.indexed ? d.firstIndex - mesh.indices.first : 0;
      args.primCount = (mesh.indexed ? d.indexCount : d.vertexCount) / 3;
      args.minVertex = mesh.indexed ? d.firstVertex - uint32_t(d.baseVertex) : 0;
      args.maxVertex = args.minVertex + d.vertexCount - 1;
      args.useUint32 = surface.indexType == VK_INDEX_TYPE_UINT32 ? 1 : 0;
      args.srcUseUint32 = mesh.indexType == VK_INDEX_TYPE_UINT32 ? 1 : 0;
      const dxvk::RasterBuffer indexSource = mesh.indexed
        ? dxvk::RasterBuffer(dxvk::DxvkBufferSlice(mesh.indices.copy), 0, indexBytes, mesh.indexType)
        : dxvk::RasterBuffer();
      utils.dispatchGenTriList(context, args, dxvk::DxvkBufferSlice(surface.indices), mesh.indexed ? &indexSource : nullptr, true);

      surfaces.push_back(bufferMeshGeometry(mesh, surface, interleaved));
    }

    if (mesh.updatable) {
      mesh.geometry = surfaces;
      mesh.lastReadFrame = ctx->getDevice()->getCurrentFrameId();
    }
    dxvk::SceneManager& sceneManager = ctx->getCommonObjects()->getSceneManager();
    if (!sceneManager.getAssetReplacer()->registerExternalMesh(mesh.handle, std::move(surfaces))) {
      sceneManager.sceneInput().add(dxvk::SceneInput::LiveMesh);
    }
  }

  // Reads [firstVertex, firstVertex + vertexCount) of an updatable mesh again from its sources and decodes the
  // submeshes the range touches again. vertexCount 0 is each selected submesh's whole range.
  // The asset replacer takes the result as a geometry refresh (RefreshGeometryEXT), so the instances refit and their
  // previous positions stay the last frame's. Runs on the CS thread.
  void rereadBufferMesh(dxvk::DxvkContext* ctx, BufferMesh& mesh, uint32_t submesh, uint32_t firstVertex, uint32_t vertexCount) {
    dxvk::SceneManager& sceneManager = ctx->getCommonObjects()->getSceneManager();
    // A refresh of a handle the asset replacer does not hold would register it again.
    if (sceneManager.getAssetReplacer()->accessExternalMesh(mesh.handle)->empty() || mesh.geometry.size() != mesh.surfaces.size()) {
      return;
    }
    std::vector<bool> touched(mesh.surfaces.size(), false);
    uint64_t lo = UINT64_MAX;
    uint64_t hi = 0;
    for (uint32_t i = 0; i < uint32_t(mesh.surfaces.size()); ++i) {
      if (submesh != UINT32_MAX && submesh != i) {
        continue;
      }
      const remixapi_SubmeshDesc& d = mesh.surfaces[i].desc;
      const uint64_t start = vertexCount == 0 ? d.firstVertex : std::max<uint64_t>(firstVertex, d.firstVertex);
      const uint64_t end = vertexCount == 0
        ? uint64_t(d.firstVertex) + d.vertexCount
        : std::min<uint64_t>(uint64_t(firstVertex) + vertexCount, uint64_t(d.firstVertex) + d.vertexCount);
      if (start >= end) {
        continue;
      }
      touched[i] = true;
      lo = std::min(lo, start);
      hi = std::max(hi, end);
    }
    if (hi == 0) {
      return;
    }

    // The decoded buffers are new for every read, as a RefreshGeometryEXT mesh's are, so work still reading the last
    // ones (the skinning context among it) is never overwritten.
    struct Fresh {
      dxvk::Rc<dxvk::DxvkBuffer> vertices;
      dxvk::Rc<dxvk::DxvkBuffer> skin;
    };
    std::vector<Fresh> fresh(mesh.surfaces.size());
    try {
      for (uint32_t i = 0; i < uint32_t(mesh.surfaces.size()); ++i) {
        if (!touched[i]) {
          continue;
        }
        const BufferMeshSurface& surface = mesh.surfaces[i];
        fresh[i].vertices = createApiBuffer(*ctx->getDevice(), surface.vertices->info().size, 0,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "Remix API buffer mesh vertices");
        if (surface.skin != nullptr) {
          fresh[i].skin = createApiBuffer(*ctx->getDevice(), surface.skin->info().size, 0,
                                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "Remix API buffer mesh skin");
        }
      }
    } catch (const dxvk::DxvkError& e) {
      dxvk::Logger::err(dxvk::str::format("UpdateMeshFromBuffers: ", e.message(), ". The mesh keeps its last vertices."));
      return;
    }

    for (uint32_t s = 0; s < uint32_t(mesh.streams.size()); ++s) {
      const BufferMeshCopy& copy = mesh.streams[s];
      if (copy.copy == nullptr) {
        continue;
      }
      const VkDeviceSize stride = mesh.strides[s];
      const VkDeviceSize start = (lo - copy.first) * stride;
      const VkDeviceSize end = std::min<VkDeviceSize>((hi - 1 - copy.first) * stride + mesh.readEnd[s], copy.size);
      if (end > start) {
        ctx->copyBuffer(copy.copy, start, copy.source, copy.sourceOffset + start, end - start);
      }
    }

    const dxvk::Rc<dxvk::DxvkContext> context(ctx);
    for (uint32_t i = 0; i < uint32_t(mesh.surfaces.size()); ++i) {
      if (!touched[i]) {
        continue;
      }
      BufferMeshSurface& surface = mesh.surfaces[i];
      surface.vertices = std::move(fresh[i].vertices);
      surface.skin = std::move(fresh[i].skin);
      const dxvk::RtxGeometryUtils::InterleavedGeometryDescriptor interleaved = decodeBufferMeshSurface(context, mesh, surface);
      // AssetReplacer::registerExternalMesh keeps every hash but the position hash, so the draw keeps its BLAS entry
      // and the new position hash makes the backend refit it.
      mesh.geometry[i] = bufferMeshGeometry(mesh, surface, interleaved);
    }
    mesh.lastReadFrame = ctx->getDevice()->getCurrentFrameId();
    std::vector<dxvk::RasterGeometry> refreshed = mesh.geometry;
    sceneManager.getAssetReplacer()->registerExternalMesh(mesh.handle, std::move(refreshed), true);
  }

  // Uploads the pending writes of the D3D9 buffers that the meshes read, before their reads are queued.
  // The caller holds s_mutex.
  void flushMeshSources(const std::vector<std::shared_ptr<BufferMesh>>& meshes) {
    for (const std::shared_ptr<BufferMesh>& mesh : meshes) {
      const auto found = s_updatableMeshSources.find(mesh->handle);
      if (found == s_updatableMeshSources.end()) {
        continue;
      }
      for (const std::shared_ptr<dxvk::RemixApiBufferSource>& source : found->second) {
        source->flushWrites();
      }
    }
  }

  void emitDeformingReads(dxvk::RemixApiDevice* remixDevice, remixapi_MeshHandle mesh) {
    std::vector<std::shared_ptr<BufferMesh>> reads;
    const auto add = [&reads](remixapi_MeshHandle handle) {
      const auto found = s_updatableMeshes.find(handle);
      if (found != s_updatableMeshes.end()) {
        reads.push_back(found->second);
      }
    };
    if (mesh != nullptr) {
      if (s_deformingMeshes.count(mesh) != 0) {
        add(mesh);
      }
    } else {
      reads.reserve(s_deformingMeshes.size());
      for (remixapi_MeshHandle handle : s_deformingMeshes) {
        add(handle);
      }
    }
    if (reads.empty()) {
      return;
    }
    flushMeshSources(reads);
    remixDevice->EmitCs<false>([cDevice = remixDevice, cReads = std::move(reads)](dxvk::DxvkContext* ctx) {
      // A deforming mesh is read once per frame, at the first draw that names it.
      const uint32_t frame = ctx->getDevice()->getCurrentFrameId();
      bool flushed = false;
      for (const std::shared_ptr<BufferMesh>& read : cReads) {
        if (read->lastReadFrame == frame) {
          continue;
        }
        if (!flushed) {
          cDevice->flushDeferredUploads();
          flushed = true;
        }
        rereadBufferMesh(ctx, *read, UINT32_MAX, 0, 0);
      }
    });
  }

  // rtx.apiRecord does not record the buffer and instance calls of v-next, so a recording that uses them replays
  // without what they make.
  void warnUnrecorded() {
    static std::atomic<bool> s_warned { false };
    if (dxvk::ApiRecorder::shouldRecord() && !s_warned.exchange(true)) {
      dxvk::Logger::warn("[ApiRecord] CreateMeshFromBuffers, UpdateMeshFromBuffers, the buffer calls (ImportD3D9Buffer "
                         "among them), SetSceneConventions and the instance calls by id are not recorded. The recording "
                         "replays without what they make and change.");
    }
  }

  // ---- Scene conventions and instances by id (remixapi_SetSceneConventions, remixapi_DescribeInstances) -----------
  // docs/RemixApi.md, "Scene conventions" and "Instances by id". The instances are retained scene entries under
  // handles of their own range. The table keeps each one's description, so an update that the scene cannot apply in
  // place describes the instance again from it, which keeps the instance's history as any describe of a live handle does.

  // Handles of v-next instances count from here, far above the ranges of CreateRetainedInstance and its batched form.
  // Guarded by s_mutex.
  uint64_t s_lastVNextInstanceHandle = uint64_t(1) << 56;

  static_assert(sizeof(remixapi_ObjectIdentityEXT) - offsetof(remixapi_ObjectIdentityEXT, bodySize) == 24,
                "The body of a flat struct is the same on x86 and x64");
  static_assert(sizeof(remixapi_InstanceStreamEXT) - offsetof(remixapi_InstanceStreamEXT, bodySize) == 64,
                "The body of a flat struct is the same on x86 and x64");

  // Returns true when a struct chained from pNext is one that the function does not read.
  bool chainHasUnknown(uint32_t function, const void* pNext) {
    bool unknown = false;
    remixapi_discovery::forEachChained(pNext, [&unknown, function](remixapi_StructType sType) {
      unknown |= remixapi_discovery::runtimeStructRevision(function, sType) == 0;
    });
    return unknown;
  }

  // Returns the first struct of the type chained from pNext, or null.
  const void* findChained(const void* pNext, remixapi_StructType sType) {
    struct Header { remixapi_StructType sType; void* pNext; };
    uint32_t walked = 0;
    for (const Header* h = static_cast<const Header*>(pNext); h != nullptr && walked < remixapi_discovery::kMaxChainLength;
         h = static_cast<const Header*>(h->pNext), ++walked) {
      if (h->sType == sType) {
        return h;
      }
      if (h->sType == REMIXAPI_STRUCT_TYPE_NONE) {
        break;
      }
    }
    return nullptr;
  }

  // A flat struct (docs/api-vnext-design.md, section 3.5) can be read when its body holds the fields of revision 1.
  template<typename T>
  bool flatBodyReadable(const T& ext) {
    constexpr uint32_t kBody = uint32_t(sizeof(T) - offsetof(T, bodySize));
    return ext.revision >= 1 && ext.bodySize >= kBody;
  }

  bool finiteFloats(const float* values, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
      if (!std::isfinite(values[i])) {
        return false;
      }
    }
    return true;
  }

  // The right, up and forward axes of a world, as SceneManager derives them from rtx.zUp and
  // rtx.leftHandedCoordinateSystem.
  void worldAxes(bool zUp, bool leftHanded, dxvk::Vector3 (&axes)[3]) {
    const dxvk::Vector3 up = zUp ? dxvk::Vector3(0.f, 0.f, 1.f) : dxvk::Vector3(0.f, 1.f, 0.f);
    const dxvk::Vector3 forward = zUp ? dxvk::Vector3(0.f, 1.f, 0.f) : dxvk::Vector3(0.f, 0.f, 1.f);
    axes[0] = leftHanded ? dxvk::cross(up, forward) : dxvk::cross(forward, up);
    axes[1] = up;
    axes[2] = forward;
  }

  // The matrix that takes the declared world to the runtime's: each declared axis to the runtime's axis of the same
  // meaning, scaled by scale. A change of handedness makes it a mirror, which the instances' facing follows.
  dxvk::Matrix4 worldToRuntime(bool zUp, bool leftHanded, float scale) {
    dxvk::Vector3 from[3];
    dxvk::Vector3 to[3];
    worldAxes(zUp, leftHanded, from);
    worldAxes(dxvk::RtxOptions::zUp(), dxvk::RtxOptions::leftHandedCoordinateSystem(), to);
    dxvk::Matrix4 m;
    for (uint32_t column = 0; column < 3; ++column) {
      for (uint32_t row = 0; row < 3; ++row) {
        float value = 0.f;
        for (uint32_t axis = 0; axis < 3; ++axis) {
          value += to[axis][row] * from[axis][column];
        }
        m[column][row] = value * scale;
      }
    }
    return m;
  }

  SceneConventions currentConventions() {
    std::lock_guard lock { s_mutex };
    return s_conventions;
  }

  // A transform of a v-next instance call, from the declared layout and world into the runtime's world.
  dxvk::Matrix4 vnextTransform(const float* transform, const SceneConventions& conventions) {
    return conventions.worldToRuntime *
           convert::tomat4(readPaletteBone(reinterpret_cast<const uint8_t*>(transform), conventions.matrixLayout));
  }

  // The floats a transform of the declared layout holds.
  uint32_t vnextTransformFloats(const SceneConventions& conventions) {
    return boneMatrixBytes(conventions.matrixLayout) / uint32_t(sizeof(float));
  }

  // A texture transform of the API (two rows of three) as the backend's, which multiplies (u, v, 0, 1).
  dxvk::Matrix4 vnextTextureTransform(const float* t) {
    bool zero = true;
    for (uint32_t i = 0; i < 6; ++i) {
      zero &= t[i] == 0.f;
    }
    if (zero) {
      return dxvk::Matrix4();
    }
    return dxvk::Matrix4 {
      t[0], t[3], 0.f, 0.f,
      t[1], t[4], 0.f, 0.f,
      0.f,  0.f,  1.f, 0.f,
      t[2], t[5], 0.f, 1.f
    };
  }

  // Checks an instance stream's layout. Its buffer is resolved when it is read.
  remixapi_ErrorCode checkInstanceStream(const remixapi_InstanceStreamEXT& ext, uint32_t matrixLayout, InstanceStream& out) {
    if (!flatBodyReadable(ext) || ext._reserved != 0 || ext.range.buffer == 0 || ext.count == 0 ||
        ext.count > REMIXAPI_INSTANCE_STREAM_MAX_COUNT || ext.stride == 0 || ext.stride % 4 != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const auto fits = [&ext](uint32_t offset, uint32_t bytes) {
      return offset % 4 == 0 && uint64_t(offset) + bytes <= ext.stride;
    };
    switch (ext.layout) {
    case REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX:
      if (!fits(ext.matrixOffset, boneMatrixBytes(matrixLayout))) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      break;
    case REMIXAPI_INSTANCE_STREAM_LAYOUT_POS_ROT_SCALE:
      if (!fits(ext.positionOffset, 12u) ||
          (ext.rotationOffset != REMIXAPI_INSTANCE_STREAM_NO_FIELD && !fits(ext.rotationOffset, 16u)) ||
          (ext.scaleOffset != REMIXAPI_INSTANCE_STREAM_NO_FIELD && !fits(ext.scaleOffset, 4u))) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      break;
    default:
      return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT;
    }
    out.range = ext.range;
    out.stride = ext.stride;
    out.count = ext.count;
    out.layout = ext.layout;
    out.matrixOffset = ext.matrixOffset;
    out.positionOffset = ext.positionOffset;
    out.rotationOffset = ext.rotationOffset;
    out.scaleOffset = ext.scaleOffset;
    out.matrixLayout = matrixLayout;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // The bytes from the start of an element to the end of the last field the stream reads.
  uint64_t streamElementEnd(const InstanceStream& stream) {
    if (stream.layout == REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX) {
      return uint64_t(stream.matrixOffset) + boneMatrixBytes(stream.matrixLayout);
    }
    uint64_t end = uint64_t(stream.positionOffset) + 3 * sizeof(float);
    if (stream.rotationOffset != REMIXAPI_INSTANCE_STREAM_NO_FIELD) {
      end = std::max<uint64_t>(end, uint64_t(stream.rotationOffset) + 4 * sizeof(float));
    }
    if (stream.scaleOffset != REMIXAPI_INSTANCE_STREAM_NO_FIELD) {
      end = std::max<uint64_t>(end, uint64_t(stream.scaleOffset) + sizeof(float));
    }
    return end;
  }

  // Reads a stream's copies as transforms relative to the instance, into out. The caller holds s_mutex.
  // Sets reason to the [SceneInput] reason of a failure.
  remixapi_ErrorCode readInstanceStream(const InstanceStream& stream, std::vector<dxvk::Matrix4>& out, dxvk::SceneInput& reason) {
    const auto found = s_buffers.find(stream.range.buffer);
    if (found == s_buffers.end()) {
      reason = dxvk::SceneInput::UnknownBuffer;
      return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
    }
    const ApiBuffer& buffer = found->second;
    const uint8_t* bytes = nullptr;
    if (buffer.hostMemory != nullptr) {
      bytes = buffer.hostMemory.get();
    } else if (buffer.cpuReadable && buffer.buffer != nullptr) {
      bytes = static_cast<const uint8_t*>(buffer.buffer->mapPtr(0));
    }
    if (bytes == nullptr) {
      reason = dxvk::SceneInput::Format;
      return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT;
    }
    const uint64_t bufferSize = buffer.size;
    if (stream.range.offset > bufferSize) {
      reason = dxvk::SceneInput::BufferRange;
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const uint64_t size = stream.range.size != 0 ? stream.range.size : bufferSize - stream.range.offset;
    const uint64_t needed = uint64_t(stream.count - 1) * stream.stride + streamElementEnd(stream);
    if (size > bufferSize - stream.range.offset || needed > size) {
      reason = dxvk::SceneInput::BufferRange;
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    out.resize(stream.count);
    for (uint32_t i = 0; i < stream.count; ++i) {
      const uint8_t* element = bytes + stream.range.offset + uint64_t(i) * stream.stride;
      if (stream.layout == REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX) {
        out[i] = convert::tomat4(readPaletteBone(element + stream.matrixOffset, stream.matrixLayout));
        continue;
      }
      float position[3];
      std::memcpy(position, element + stream.positionOffset, sizeof(position));
      float rotation[4] = { 0.f, 0.f, 0.f, 1.f };
      if (stream.rotationOffset != REMIXAPI_INSTANCE_STREAM_NO_FIELD) {
        std::memcpy(rotation, element + stream.rotationOffset, sizeof(rotation));
        const float length = std::sqrt(rotation[0] * rotation[0] + rotation[1] * rotation[1] +
                                       rotation[2] * rotation[2] + rotation[3] * rotation[3]);
        if (length > 0.f) {
          for (float& component : rotation) {
            component /= length;
          }
        }
      }
      float scale = 1.f;
      if (stream.scaleOffset != REMIXAPI_INSTANCE_STREAM_NO_FIELD) {
        std::memcpy(&scale, element + stream.scaleOffset, sizeof(scale));
      }
      dxvk::Matrix4 placement(dxvk::Vector4(rotation[0], rotation[1], rotation[2], rotation[3]),
                              dxvk::Vector3(position[0], position[1], position[2]));
      for (uint32_t column = 0; column < 3; ++column) {
        for (uint32_t row = 0; row < 3; ++row) {
          placement[column][row] *= scale;
        }
      }
      out[i] = placement;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // One description of DescribeInstances, converted on the calling thread.
  struct VNextDescription {
    uint64_t id = 0;
    bool identified = false;
    uint64_t engineObject = 0;
    uint32_t generation = 0;
    bool inheritHistory = false;
    bool visible = true;
    dxvk::frontend::SceneInstanceDesc desc;
    std::optional<InstanceStream> stream;
  };

  // Converts a description, or returns why it cannot be described. Takes s_mutex.
  remixapi_ErrorCode toVNextDescription(const remixapi_InstanceDescInfo& info, const SceneConventions& conventions,
                                        VNextDescription& out) {
    constexpr uint32_t kKnownFlags = REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN | REMIXAPI_VNEXT_FLAG_STRICT_CHAIN;
    if (info.sType != REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO || info.id == 0 || info.mesh == nullptr ||
        (info.flags & ~kKnownFlags) != 0 || info._reserved != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if ((info.flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0 && chainHasUnknown(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, info.pNext)) {
      return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
    }
    if (!finiteFloats(info.transform, vnextTransformFloats(conventions))) {
      countInput(dxvk::SceneInput::Transform);
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    // The remixapi_InstanceInfo extensions are read through an instance info that shares the chain.
    remixapi_InstanceInfo legacy {};
    legacy.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO;
    legacy.pNext = info.pNext;
    legacy.categoryFlags = info.categoryFlags;
    legacy.mesh = info.mesh;
    legacy.doubleSided = info.doubleSided;
    const dxvk::SceneInput unreadable = checkInstanceInfo(legacy);
    if (unreadable != dxvk::SceneInput::Count) {
      countInput(unreadable);
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (const void* found = findChained(info.pNext, REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT)) {
      const auto& identity = *static_cast<const remixapi_ObjectIdentityEXT*>(found);
      if (!flatBodyReadable(identity) || (identity.flags & ~REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY) != 0) {
        countInput(dxvk::SceneInput::Data);
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      out.identified = true;
      out.engineObject = identity.engineObject;
      out.generation = identity.generation;
      out.inheritHistory = (identity.flags & REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY) != 0;
    }
    if (const void* found = findChained(info.pNext, REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT)) {
      if (pnext::find<remixapi_InstanceInfoGpuInstancingEXT>(&legacy) != nullptr) {
        countInput(dxvk::SceneInput::Data);
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      InstanceStream stream;
      const remixapi_ErrorCode status = checkInstanceStream(*static_cast<const remixapi_InstanceStreamEXT*>(found),
                                                            conventions.matrixLayout, stream);
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        countInput(status == REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT ? dxvk::SceneInput::Format : dxvk::SceneInput::Data);
        return status;
      }
      out.stream = stream;
    }
    // toSceneInstanceDesc takes s_mutex for the mesh's skinning and deforming state, so it runs without it.
    out.desc = convert::toSceneInstanceDesc(legacy);
    out.desc.objectToWorld = vnextTransform(info.transform, conventions);
    out.desc.textureTransform = vnextTextureTransform(info.textureTransform);
    if (out.stream.has_value()) {
      dxvk::SceneInput reason = dxvk::SceneInput::Count;
      std::lock_guard lock { s_mutex };
      const remixapi_ErrorCode status = readInstanceStream(*out.stream, out.desc.gpuInstancing, reason);
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        countInput(reason);
        return status;
      }
    }
    out.id = info.id;
    out.visible = (info.flags & REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN) == 0;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  dxvk::scene::SceneCommand sceneUpdate(uint64_t handle, uint32_t flags, const dxvk::Matrix4& objectToWorld, bool visible) {
    dxvk::scene::SceneCommand command;
    command.type = dxvk::scene::SceneCommand::Type::Update;
    command.handle = handle;
    command.update.handle = handle;
    command.update.flags = flags;
    command.update.objectToWorld = objectToWorld;
    command.update.visible = visible;
    return command;
  }

  dxvk::scene::SceneCommand sceneDestroy(uint64_t handle) {
    dxvk::scene::SceneCommand command;
    command.type = dxvk::scene::SceneCommand::Type::Destroy;
    command.handle = handle;
    return command;
  }
}

extern "C"
{
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_AutoInstancePersistentLights(void) try {
    REMIX_FORK_RECORD0(AutoInstancePersistentLights);
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    // Drain pending work and apply on render thread at a safe point
    // The drained work is emitted under s_mutex, so another thread's draw of a drained mesh reaches the command stream
    // after its create.
    std::unique_lock lock { s_mutex };
    PendingLightChanges lightChanges = takePendingLightChanges();
    std::vector<PendingMeshCreate> meshCreates;
    meshCreates.swap(s_pendingMeshCreates);
    s_hasPendingMeshCreates.store(false);
    // Native-present fast path. With no C-API scene work queued this frame and no external light ever
    // registered, there is nothing to apply or re-instance. An empty CS chunk (and an extra LockDevice)
    // on every native D3D9 Present disturbs the light pipeline, so this skips to the self-gating overlay
    // flush. C-API light users set s_externalLightApiUsed and keep the per-frame path.
    const bool hasPendingApiWork = !lightChanges.empty() || !meshCreates.empty();
    if (!hasPendingApiWork && !s_externalLightApiUsed.load(std::memory_order_relaxed)) {
      lock.unlock();
      dxvk::fork_hooks::presentScreenOverlayFlush(remixDevice);
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    auto devLock = remixDevice->LockDevice();
    remixDevice->EmitCs([lightChanges = std::move(lightChanges), meshCreates = std::move(meshCreates)](dxvk::DxvkContext* ctx) mutable {
      applyPendingLightChangesOnCs(ctx, lightChanges);

      // Apply any mesh creates not already flushed by remixapi_DrawInstance
      applyPendingMeshCreatesOnCs(ctx, meshCreates);

      // Ensure persistent auto-instancing happens every frame
      ctx->getCommonObjects()->getSceneManager().getLightManager().queueAutoInstancePersistent();
    });

    // Forward any pending screen overlay to the render thread for this frame.
    dxvk::fork_hooks::presentScreenOverlayFlush(remixDevice);

    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("AutoInstancePersistentLights")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateLightDefinition(
    remixapi_LightHandle handle,
    const remixapi_LightInfo* info) try {
    REMIX_FORK_RECORD(UpdateLightDefinition, handle, info);
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!handle || !info) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, info->pNext);
    // An update can create-or-replace an external light, so treat it as
    // external-light usage for the persistent re-instancing gate.
    s_externalLightApiUsed.store(true, std::memory_order_relaxed);
    // Handle dome light update if present in pNext chain
    if (auto extDome = pnext::find<remixapi_LightInfoDomeEXT>(info)) {
      auto cTransform = convert::tomat4(extDome->transform);
      auto cTexturePath = convert::topath(extDome->colorTexture);
      auto cRadiance = convert::tovec3(info->radiance);
      {
        std::lock_guard lock { s_mutex };
        s_pendingDomeUpdates.push_back(PendingDomeUpdate{ handle, cTransform, cTexturePath, cRadiance });
      }
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }

    // For analytical lights require base LightInfo; convert immediately
    if (info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    auto rt = convert::toRtLight(*info);
    if (!rt.has_value()) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // Set the isDynamic flag from the LightInfo
    rt->isDynamic = info->isDynamic;

    // Set the ignoreViewModel flag from the LightInfo
    rt->ignoreViewModel = info->ignoreViewModel;

    {
      std::lock_guard lock { s_mutex };
      emitLightAssetKey(remixDevice, info->pNext, handle);
      s_pendingLightUpdates.push_back(PendingLightUpdate{ handle, std::move(rt) });
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("UpdateLightDefinition")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_RegisterCallbacks(
    PFN_remixapi_BridgeCallback beginSceneCallback,
    PFN_remixapi_BridgeCallback endSceneCallback,
    PFN_remixapi_BridgeCallback presentCallback) try {
    REMIX_FORK_RECORD(RegisterCallbacks, beginSceneCallback, endSceneCallback, presentCallback);
    dxvk::fork_hooks::registerCallbacks(beginSceneCallback, endSceneCallback, presentCallback);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("RegisterCallbacks")

  remixapi_UIState REMIXAPI_CALL remixapi_GetUIState(void) try {
    return dxvk::fork_hooks::getUiState(tryAsDxvk());
  } catch (...) {
    dxvk::remix_api::reportFailedCall("GetUIState");
    return REMIXAPI_UI_STATE_NONE;
  }

  remixapi_ErrorCode REMIXAPI_CALL remixapi_SetUIState(remixapi_UIState state) try {
    REMIX_FORK_RECORD(SetUIState, state);
    return dxvk::fork_hooks::setUiState(tryAsDxvk(), state);
  } REMIXAPI_CATCH("SetUIState")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawScreenOverlay(
    const void*     pPixelData,
    uint32_t        width,
    uint32_t        height,
    remixapi_Format format,
    float           opacity) try {
    REMIX_FORK_RECORD(DrawScreenOverlay, pPixelData, width, height, format, opacity);
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    std::lock_guard lock { s_mutex };
    return dxvk::fork_hooks::drawScreenOverlay(remixDevice, pPixelData, width, height, format, opacity);
  } REMIXAPI_CATCH("DrawScreenOverlay")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_SetDistortionVolumes(
    const remixapi_DistortionVolume* volumes,
    uint32_t count) try {
    if (volumes == nullptr && count != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    std::vector<remixapi_DistortionVolume> copy(volumes, volumes + std::min(count, REMIXAPI_MAX_DISTORTION_VOLUMES));
    dxvk::RtxExternalEffects::instance().setDistortionVolumes(std::move(copy));
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("SetDistortionVolumes")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_SetGameValue(
    const char* key,
    const char* value) try {
    REMIX_FORK_RECORD(SetGameValue, key, value);
    if (!key || key[0] == '\0' || !value) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    dxvk::fork_game_state::GameStateStore::get().set(
      std::string{ key }, std::string{ value });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("SetGameValue")

  remixapi_ErrorCode REMIXAPI_CALL remixapi_GetGameValue(
    const char* key,
    char*       out_buffer,
    uint32_t    in_buffer_size,
    uint32_t*   out_actual_size) try {
    REMIX_FORK_RECORD(GetGameValue, key, out_buffer, in_buffer_size, out_actual_size);
    if (key == nullptr || key[0] == '\0') {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (out_actual_size == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (in_buffer_size > 0 && out_buffer == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    std::string value;
    if (!dxvk::fork_game_state::GameStateStore::get().tryGet(std::string{ key }, value)) {
      *out_actual_size = 0;
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }

    const uint32_t needed = static_cast<uint32_t>(value.size()) + 1u;
    *out_actual_size = needed;
    if (in_buffer_size >= needed) {
      std::memcpy(out_buffer, value.data(), value.size());
      out_buffer[value.size()] = '\0';
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("GetGameValue")

  // ---- Retained instances (after doodlum/dxvk-remix 5e39a218a) -----------
  // See remix_c.h. Conversion runs on the calling thread and touches nothing shared.
  // Each call then pushes one batch into the scene's lock-free command queue,
  // however many objects it carries.

  static std::atomic<uint64_t> s_nextRetainedInstance { 0 };

  // create: the handle is new (CreateRetainedInstance). Otherwise it must be live (UpdateRetainedInstance).
  static remixapi_ErrorCode setRetainedInstance(uint64_t handle, const remixapi_InstanceInfo* info, bool create) {
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!info || info->sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO || !info->mesh || !handle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_RETAINED_INSTANCE, info->pNext);
    const dxvk::SceneInput unreadable = checkInstanceInfo(*info);
    if (unreadable != dxvk::SceneInput::Count) {
      countInput(unreadable);
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    // A batched CreateMesh must be registered before a draw names it.
    flushPendingMeshes(remixDevice);
    dxvk::frontend::PreparedInstance instance = convert::toPreparedInstance(*info);
    if (!instance) {
      countInput(instance.input());
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    std::vector<dxvk::scene::SceneCommand> commands;
    commands.push_back(sceneDescribe(create ? dxvk::scene::SceneCommand::Type::Create : dxvk::scene::SceneCommand::Type::Describe,
                                     handle, std::move(instance)));
    pushSceneCommands(remixDevice, std::move(commands));
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateTexture(
      const remixapi_TextureUpdateInfo* infos, uint32_t count) try {
    REMIX_FORK_RECORD(UpdateTexture, infos, count, &dxvk::fork_hooks::updatableTextureElementSize);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::UpdateTexture, count }; // rtx.profile.detailedLogging
    return dxvk::fork_hooks::updateTexture(tryAsDxvk(), s_mutex, infos, count);
  } REMIXAPI_CATCH("UpdateTexture")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateMaterial(
      remixapi_MaterialHandle handle, const remixapi_MaterialInfo* info) try {
    REMIX_FORK_RECORD(UpdateMaterial, handle, info);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::UpdateMaterial, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_MATERIAL_INFO ||
        (info->hash != 0 && info->hash != reinterpret_cast<uint64_t>(handle))) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const dxvk::ApiMaterialSummary next { materialDigest(*info), dxvk::apiMaterialRebuildState(*info, s_apiVersion), dxvk::apiMaterialKind(*info) };

    {
      std::lock_guard lock { s_mutex };
      auto live = s_liveMaterials.find(handle);
      if (live == s_liveMaterials.end()) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const dxvk::ApiMaterialChange change = dxvk::classifyApiMaterialChange(live->second, next);
      if (change == dxvk::ApiMaterialChange::KindChange) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      if (change == dxvk::ApiMaterialChange::None) {
        return REMIXAPI_ERROR_CODE_SUCCESS;
      }
      remixDevice->EmitCs([cHandle = handle,
                           cMaterialData = convert::toRtMaterialWithoutTexturePreload(*info),
                           cPreloadSrc = convert::makePreloadSource(*info),
                           cRebuild = change == dxvk::ApiMaterialChange::RebuildUsers](dxvk::DxvkContext* ctx) {
        ctx->getCommonObjects()->getSceneManager().updateExternalMaterial(
          *ctx, cHandle, convert::toRtMaterialFinalized(*ctx, cMaterialData, cPreloadSrc), cRebuild);
      });
      live->second = next;
    }
    emitAssetKey(remixDevice, info->pNext, reinterpret_cast<uint64_t>(handle), false);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("UpdateMaterial")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateConfigLayer(
      const remixapi_ConfigLayerInfoEXT* info, uint64_t* out_handle) try {
    REMIX_FORK_RECORD(CreateConfigLayer, info, out_handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::ConfigLayer, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const bool hasFile = info->confPath != nullptr && info->confPath[0] != L'\0';
    const bool inMemory = info->values_values != nullptr || info->values_count != 0 || info->layerName != nullptr;
    if (hasFile == inMemory) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    float strength = info->initialStrength;
    float threshold = info->initialThreshold;
    if (!dxvk::sanitizeLayerBlendValue(strength) || !dxvk::sanitizeLayerBlendValue(threshold)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    std::string path;
    std::string values;
    dxvk::Config config;
    if (inMemory) {
      if (!info->layerName || !dxvk::isValidHostLayerName(info->layerName) || !info->values_values || info->values_count == 0) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      path = info->layerName;
      for (uint32_t i = 0; i < info->values_count; ++i) {
        const remixapi_ConfigLayerValue& entry = info->values_values[i];
        if (!entry.key || !entry.value || std::strpbrk(entry.value, "\r\n") != nullptr) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        const dxvk::RtxOptionImpl* option = dxvk::RtxOptionImpl::getOptionByFullName(std::string { entry.key });
        if (!option || !option->isValidConfigValue(entry.value)) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        config.setOption(entry.key, std::string { entry.value });
        values += std::string { entry.key } + " = " + entry.value + "\n";
      }
    } else {
      // The parser takes a missing file for an empty one, so the file is opened here first.
      if (!std::ifstream(info->confPath).is_open()) {
        return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
      }
      // An absolute path keeps one file on one key, whichever way the host spells it.
      std::error_code pathError;
      const std::filesystem::path absolute = std::filesystem::absolute(info->confPath, pathError);
      path = dxvk::str::fromws(pathError ? info->confPath : absolute.c_str());

      // A hash option's reader throws on a bad value, so a value no known option can read does not reach the render thread.
      const dxvk::Config parsed = dxvk::Config::getOptionLayerConfig(path);
      for (const auto& [key, value] : parsed.getOptions()) {
        const dxvk::RtxOptionImpl* option = dxvk::RtxOptionImpl::getOptionByFullName(key);
        if (option != nullptr && !option->isValidConfigValue(value)) {
          dxvk::Logger::warn(dxvk::str::format("[RTX Option]: Config layer ", path, ": dropped ", key, " = ", value));
          continue;
        }
        config.setOption(key, std::string { value });
      }
    }
    const uint32_t priority = dxvk::clampHostLayerPriority(info->priority);

    std::lock_guard lock { s_mutex };
    if (inMemory) {
      for (const auto& [liveHandle, live] : s_hostConfigLayers) {
        if (live.inMemory && live.path == path && (live.priority != priority || live.values != values)) {
          return REMIXAPI_ERROR_CODE_ALREADY_EXISTS;
        }
      }
    }
    const uint64_t handle = ++s_lastHostConfigLayer;
    s_hostConfigLayers.emplace(handle, HostConfigLayer { path, priority, { strength, threshold }, inMemory, std::move(values) });
    dxvk::RollbackGuard undoRegistration { [handle]() { s_hostConfigLayers.erase(handle); } };
    remixDevice->EmitCs([cPath = path, cPriority = priority, cConfig = std::move(config), cInMemory = inMemory,
                         cBlend = *combinedHostBlend(path, priority), cStrength = strength, cThreshold = threshold](dxvk::DxvkContext*) {
      std::lock_guard<std::mutex> optionLock(dxvk::RtxOptionImpl::getUpdateMutex());
      // An empty file path makes the layer one that no save reaches.
      const std::string filePath = cInMemory ? std::string() : cPath;
      if (dxvk::RtxOptionLayer* layer = dxvk::RtxOptionManager::acquireLayer(filePath, { cPriority, cPath }, cStrength, cThreshold, false, &cConfig)) {
        layer->setHostBlend(cBlend);
      }
    });
    undoRegistration.commit();
    *out_handle = handle;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateConfigLayer")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetConfigLayerBlends(
      const remixapi_ConfigLayerBlend* blends, uint32_t count) try {
    REMIX_FORK_RECORD(SetConfigLayerBlends, blends, count);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::ConfigLayer, count }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!blends) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    std::vector<dxvk::RtxOptionLayerHostBlend> sanitized(count);
    for (uint32_t i = 0; i < count; ++i) {
      sanitized[i] = { blends[i].strength, blends[i].threshold };
      if (!dxvk::sanitizeLayerBlendValue(sanitized[i].strength) || !dxvk::sanitizeLayerBlendValue(sanitized[i].threshold)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }

    std::lock_guard lock { s_mutex };
    for (uint32_t i = 0; i < count; ++i) {
      if (s_hostConfigLayers.find(blends[i].handle) == s_hostConfigLayers.end()) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    // sanitized holds the previous blends from here on. The undo runs backwards, because a handle can be listed twice.
    dxvk::RollbackGuard undoBlends { [&]() {
      for (uint32_t i = count; i-- > 0;) {
        std::swap(s_hostConfigLayers[blends[i].handle].blend, sanitized[i]);
      }
    } };
    for (uint32_t i = 0; i < count; ++i) {
      std::swap(s_hostConfigLayers[blends[i].handle].blend, sanitized[i]);
    }

    struct LayerBlend {
      std::string path;
      uint32_t priority;
      dxvk::RtxOptionLayerHostBlend blend;
    };
    std::vector<LayerBlend> layerBlends;
    layerBlends.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      const HostConfigLayer& layer = s_hostConfigLayers[blends[i].handle];
      layerBlends.push_back({ layer.path, layer.priority, *combinedHostBlend(layer.path, layer.priority) });
    }
    remixDevice->EmitCs([cBlends = std::move(layerBlends)](dxvk::DxvkContext*) {
      for (const LayerBlend& blend : cBlends) {
        applyHostConfigBlend(blend.path, blend.priority, blend.blend);
      }
    });
    undoBlends.commit();
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("SetConfigLayerBlends")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyConfigLayer(uint64_t handle) try {
    REMIX_FORK_RECORD(DestroyConfigLayer, handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::ConfigLayer, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    std::lock_guard lock { s_mutex };
    auto found = s_hostConfigLayers.find(handle);
    if (found == s_hostConfigLayers.end()) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    auto removed = s_hostConfigLayers.extract(found);
    dxvk::RollbackGuard undoRemoval { [&removed]() { s_hostConfigLayers.insert(std::move(removed)); } };
    const HostConfigLayer& layer = removed.mapped();
    remixDevice->EmitCs([cPath = layer.path, cPriority = layer.priority,
                         cRemaining = combinedHostBlend(layer.path, layer.priority)](dxvk::DxvkContext*) {
      releaseHostConfigLayer(cPath, cPriority, cRemaining);
    });
    undoRemoval.commit();
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DestroyConfigLayer")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetConfigValue(
      const char* key, char* value, uint32_t* inout_size) try {
    REMIX_FORK_RECORD(GetConfigValue, key, value, inout_size);
    if (!key || key[0] == '\0' || !inout_size) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    dxvk::RtxOptionImpl* option = dxvk::RtxOptionImpl::getOptionByFullName(std::string { key });
    if (!option) {
      return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
    }
    std::string text;
    {
      std::lock_guard<std::mutex> optionLock(dxvk::RtxOptionImpl::getUpdateMutex());
      text = option->getResolvedValueAsString();
    }
    const uint32_t needed = uint32_t(text.size()) + 1;
    if (!value) {
      *inout_size = needed;
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (*inout_size < needed) {
      *inout_size = needed;
      return REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL;
    }
    std::memcpy(value, text.c_str(), needed);
    *inout_size = needed;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("GetConfigValue")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateRetainedInstance(
      const remixapi_InstanceInfo* info, uint64_t* out_handle) try {
    REMIX_FORK_RECORD(CreateRetainedInstance, info, out_handle);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::CreateRetained, 1 }; // rtx.profile.detailedLogging
    if (!out_handle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const uint64_t handle = ++s_nextRetainedInstance;
    const auto result = setRetainedInstance(handle, info, true);
    if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
      *out_handle = handle;
    }
    return result;
  } REMIXAPI_CATCH("CreateRetainedInstance")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateRetainedInstance(
      uint64_t handle, const remixapi_InstanceInfo* info) try {
    REMIX_FORK_RECORD(UpdateRetainedInstance, handle, info);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::UpdateRetained, 1 }; // rtx.profile.detailedLogging
    return setRetainedInstance(handle, info, false);
  } REMIXAPI_CATCH("UpdateRetainedInstance")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateRetainedInstances(
      const remixapi_RetainedInstanceUpdate* updates, uint32_t count) try {
    REMIX_FORK_RECORD(UpdateRetainedInstances, updates, count);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::UpdateRetainedBatch, count }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!updates) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    struct Converted {
      uint64_t handle;
      dxvk::Matrix4 transform;
      uint32_t flags;
      bool visible;
    };
    std::vector<Converted> converted;
    converted.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      const auto& u = updates[i];
      if (!u.handle) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      converted.push_back(Converted {
        u.handle,
        (u.flags & REMIXAPI_RETAINED_UPDATE_TRANSFORM) ? convert::tomat4(u.transform) : dxvk::Matrix4 {},
        u.flags,
        u.visible != 0 });
    }
    std::vector<dxvk::scene::SceneCommand> commands(converted.size());
    for (size_t i = 0; i < converted.size(); ++i) {
      commands[i].type = dxvk::scene::SceneCommand::Type::Update;
      commands[i].handle = converted[i].handle;
      commands[i].update.handle = converted[i].handle;
      commands[i].update.flags = converted[i].flags;
      commands[i].update.objectToWorld = converted[i].transform;
      commands[i].update.visible = converted[i].visible;
    }
    pushSceneCommands(remixDevice, std::move(commands));
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("UpdateRetainedInstances")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyRetainedInstances(
      const uint64_t* handles, uint32_t count) try {
    REMIX_FORK_RECORD(DestroyRetainedInstances, handles, count);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DestroyRetained, count }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!handles) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    std::vector<dxvk::scene::SceneCommand> commands(count);
    for (uint32_t i = 0; i < count; ++i) {
      commands[i].type = dxvk::scene::SceneCommand::Type::Destroy;
      commands[i].handle = handles[i];
    }
    pushSceneCommands(remixDevice, std::move(commands));
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DestroyRetainedInstances")

  // Batched CreateRetainedInstance (remix_c.h): one queue push for all of them.
  // Nothing is created unless every description is valid.
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateRetainedInstances(
      const remixapi_InstanceInfo* infos, uint32_t count, uint64_t* out_handles) try {
    REMIX_FORK_RECORD(CreateRetainedInstances, infos, count, out_handles);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::CreateRetained, count }; // rtx.profile.detailedLogging
    return createRetainedInstances(infos, count, out_handles);
  } REMIXAPI_CATCH("CreateRetainedInstances")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawRetainedInstances(const float* sceneOrigin) try {
    REMIX_FORK_RECORD(DrawRetainedInstances, sceneOrigin);
    const dxvk::perf::ApiScope perfApiScope { dxvk::perf::Api::DrawRetained, 1 }; // rtx.profile.detailedLogging
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    dxvk::Vector3 origin { 0.f, 0.f, 0.f };
    if (sceneOrigin) {
      for (uint32_t i = 0; i < 3; ++i) {
        if (!std::isfinite(sceneOrigin[i])) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
      }
      origin = dxvk::Vector3 { sceneOrigin[0], sceneOrigin[1], sceneOrigin[2] };
    }
    dxvk::fork_hooks::notifyBeginScene();
    std::vector<dxvk::scene::SceneCommand> commands(1);
    commands[0].type = dxvk::scene::SceneCommand::Type::Frame;
    commands[0].origin = origin;
    pushSceneCommands(remixDevice, std::move(commands));
    std::lock_guard lock { s_mutex };
    // The deforming meshes are read before the drain builds the frame's retained instances.
    if (s_deformingMeshCount.load(std::memory_order_relaxed) != 0) {
      emitDeformingReads(remixDevice, nullptr);
    }
    remixDevice->EmitCs<false>([cBound = sceneCommandsIssued(remixDevice)](dxvk::DxvkContext* dxvkCtx) {
      static_cast<dxvk::RtxContext*>(dxvkCtx)->drainSceneCommands(cBound);
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DrawRetainedInstances")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_RegisterHostSetting(
      const remixapi_HostSettingInfo* info, remixapi_HostSettingHandle* out_handle) try {
    REMIX_FORK_RECORD(RegisterHostSetting, info, out_handle);
    if (out_handle) {
      *out_handle = 0;
    }
    if (!info || !out_handle || info->structSize < sizeof(remixapi_HostSettingInfo)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const uint32_t handle = dxvk::host_settings::registerSetting(*info);
    if (handle == 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    *out_handle = handle;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("RegisterHostSetting")

  REMIXAPI uint64_t REMIXAPI_CALL remixapi_GetHostSettingsGeneration(void) try {
    return dxvk::host_settings::generation();
  } catch (...) {
    dxvk::remix_api::reportFailedCall("GetHostSettingsGeneration");
    return 0;
  }

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetHostSettingValue(
      remixapi_HostSettingHandle handle, double* out_value) try {
    if (!out_value) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    return dxvk::host_settings::getValue(handle, *out_value)
      ? REMIXAPI_ERROR_CODE_SUCCESS : REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  } REMIXAPI_CATCH("GetHostSettingValue")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetHostSettingValue(
      remixapi_HostSettingHandle handle, double value) try {
    REMIX_FORK_RECORD(SetHostSettingValue, handle, value);
    return dxvk::host_settings::setValue(handle, value)
      ? REMIXAPI_ERROR_CODE_SUCCESS : REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  } REMIXAPI_CATCH("SetHostSettingValue")

  REMIXAPI void REMIXAPI_CALL remixapi_ClearHostSettings(void) try {
    REMIX_FORK_RECORD0(ClearHostSettings);
    dxvk::host_settings::clear();
  } catch (...) {
    dxvk::remix_api::reportFailedCall("ClearHostSettings");
  }

  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetSpecGlossMaterialVersion(void) {
    return 1;
  }

  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetMaterialAlbedoTintVersion(void) {
    return 1;
  }

  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetSecondaryTexcoordVersion(void) {
    return 2;
  }

  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetClearCoatMaterialVersion(void) {
    return 1;
  }

  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetSkyLitParticleMaterialVersion(void) {
    return 1;
  }

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawParticleBatch(const remixapi_ParticleBatchInfo* info) try {
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (info == nullptr || !dxvk::host_particles::checkBatch(*info)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    ScopedCpuProfileZone();
    dxvk::fork_hooks::notifyBeginScene();

    // The copy into world space runs on the caller's thread, so the render thread only sorts and uploads.
    dxvk::RtxRasterParticles::HostBatch batch;
    uint32_t skippedQuads = 0;
    dxvk::host_particles::copyQuads(*info, batch.vertices, skippedQuads);
    static std::atomic<bool> s_warnedNonFinite { false };
    if (skippedQuads && !s_warnedNonFinite.exchange(true)) {
      dxvk::Logger::warn("[RasterParticles] remixapi_DrawParticleBatch: quads with a position that is not finite are not drawn.");
    }
    if (batch.vertices.empty()) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    batch.texture = info->texture;
    batch.flags = info->flags;
    batch.additive = info->blendMode == REMIXAPI_PARTICLE_BLEND_ADDITIVE;
    batch.emission = dxvk::Vector3(info->emission[0], info->emission[1], info->emission[2]);
    batch.softDistance = info->softDistance;
    batch.skyLight = info->skyLight;

    std::lock_guard lock { s_mutex };
    remixDevice->EmitCs<false>([cBatch = std::move(batch)](dxvk::DxvkContext* dxvkCtx) mutable {
      dxvk::RtxContext& ctx = *static_cast<dxvk::RtxContext*>(dxvkCtx);
      ctx.getCommonObjects()->metaRasterParticles().queueHostBatch(ctx, std::move(cBatch));
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DrawParticleBatch")

  // remixapi_InstanceInfoMaterialOverrideEXT revision. The override itself is always
  // honoured; rtx.hostImport.shareGeometryAcrossMaterials only controls geometry sharing.
  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetInstanceMaterialOverrideVersion(void) {
    return 1;
  }

  // rtx.vramBudget state for the host. Lock-free; any thread.
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetMemoryPressure(remixapi_MemoryPressureInfo* out_info) try {
    REMIX_FORK_RECORD(GetMemoryPressure, out_info);
    if (!out_info || out_info->structSize < sizeof(remixapi_MemoryPressureInfo)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const dxvk::vram_budget::HostInfo info = dxvk::vram_budget::hostInfo();
    out_info->structSize         = sizeof(remixapi_MemoryPressureInfo);
    out_info->level              = info.level;
    out_info->requestHostRelease = info.requestHostRelease;
    out_info->usageBytes         = info.usageBytes;
    out_info->budgetBytes        = info.budgetBytes;
    out_info->bytesToRelease     = info.bytesToRelease;
    out_info->frame              = info.frame;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("GetMemoryPressure")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetMemoryReport(remixapi_MemoryReport* out_report) try {
    // The 32-bit bridge copies the struct between processes of different pointer sizes.
    static_assert(sizeof(remixapi_MemoryReport) == 832);
    if (!out_report || out_report->structSize < sizeof(remixapi_MemoryReport)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    dxvk::Rc<dxvk::DxvkDevice> device;
    {
      // The reference keeps the device while another thread shuts the API down.
      std::lock_guard lock { s_mutex };
      if (dxvk::RemixApiDevice* remixDevice = tryAsDxvk()) {
        device = remixDevice->GetDXVKDevice();
      }
    }
    if (device == nullptr) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    const auto figures = device->getCommon()->metaMemoryReport().figures();

    remixapi_MemoryReport report = {};
    report.structSize                 = sizeof(remixapi_MemoryReport);
    report.frame                      = figures.frame;
    report.videoMemoryBudgetBytes     = figures.videoMemoryBudgetBytes;
    report.videoMemoryUsedBytes       = figures.videoMemoryUsedBytes;
    report.unusedBlockBytes           = figures.unusedBlockBytes;
    report.processSystemMemoryBytes   = figures.processSystemMemoryBytes;
    report.availableSystemMemoryBytes = figures.availableSystemMemoryBytes;

    using Category = dxvk::DxvkMemoryStats::Category;
    constexpr std::pair<uint32_t, Category> kContents[] = {
      { REMIXAPI_MEMORY_CONTENT_GAME_TEXTURES, Category::AppTexture },
      { REMIXAPI_MEMORY_CONTENT_GAME_BUFFERS, Category::AppBuffer },
      { REMIXAPI_MEMORY_CONTENT_MATERIAL_TEXTURES, Category::RTXMaterialTexture },
      { REMIXAPI_MEMORY_CONTENT_MESHES, Category::RTXReplacementGeometry },
      { REMIXAPI_MEMORY_CONTENT_SCENE_GEOMETRY, Category::RTXSceneGeometry },
      { REMIXAPI_MEMORY_CONTENT_ACCELERATION_STRUCTURES, Category::RTXAccelerationStructure },
      { REMIXAPI_MEMORY_CONTENT_OPACITY_MICROMAPS, Category::RTXOpacityMicromap },
      { REMIXAPI_MEMORY_CONTENT_RENDER_TARGETS, Category::RTXRenderTarget },
      { REMIXAPI_MEMORY_CONTENT_OTHER_BUFFERS, Category::RTXBuffer },
    };
    static_assert(std::size(kContents) == Category::Last - Category::First + 1, "Every category has a place in the report.");
    for (const auto& [index, category] : kContents) {
      const auto& content = figures.contents[category];
      report.contents[index] = { content.videoMemoryBytes, content.keptBytes, content.displacedBytes, content.movedBytes, content.refusedCount };
    }

    const auto amount = [](const dxvk::RtxMemoryReport::Amount& value) { return remixapi_MemoryAmount { value.bytes, value.count, 0 }; };
    report.releasedTextures            = amount(figures.releasedImages);
    report.releasedTexturesInMaterials = amount(figures.releasedImagesInMaterials);
    report.releasedTexturesForTagging  = amount(figures.releasedImagesForTagging);
    report.releasedImportTextures      = amount(figures.releasedImportTextures);
    report.unusedGeometry              = amount(figures.unusedGeometry);
    report.unusedMeshes                = amount(figures.unusedMeshes);
    report.unusedMaterials             = amount(figures.unusedMaterials);
    report.unusedTextures              = amount(figures.unusedTextures);
    report.droppedCount                = figures.droppedCount + figures.outOfView.drops;
    report.returnedCount               = figures.returnedCount + figures.outOfView.returns;
    *out_report = report;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("GetMemoryReport")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryStructSupport(
      uint32_t function, remixapi_StructType sType, uint32_t* out_revision) try {
    if (!out_revision || !remixapi_discovery::isKnownFunction(function)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    *out_revision = remixapi_discovery::runtimeStructRevision(function, sType);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("QueryStructSupport")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_TakeIgnoredStructs(
      remixapi_IgnoredStruct* out_entries, uint32_t capacity, uint32_t* out_count) try {
    if (!out_count) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    *out_count = s_ignoredStructs.take(out_entries, capacity);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("TakeIgnoredStructs")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryFormatSupport(
      uint32_t use, uint32_t format, remixapi_Bool* out_supported) try {
    if (!out_supported) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (use == REMIXAPI_FORMAT_USE_INDEX) {
      *out_supported = format == uint32_t(VK_INDEX_TYPE_UINT16) || format == uint32_t(VK_INDEX_TYPE_UINT32);
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (use >= REMIXAPI_FORMAT_USE_VERTEX_BASE && use <= REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_LAYER_WEIGHTS) {
      *out_supported = bufferMeshFormatSupported(use - REMIXAPI_FORMAT_USE_VERTEX_BASE, format);
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (use == REMIXAPI_FORMAT_USE_TEXTURE) {
      dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
      dxvk::DxvkDevice* device = remixDevice != nullptr ? remixDevice->GetDXVKDevice().ptr() : nullptr;
      *out_supported = dxvk::remix_material::textureFormatSupported(device, format) ? 1u : 0u;
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  } REMIXAPI_CATCH("QueryFormatSupport")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateBufferFromData(
      const void* data, uint64_t size, remixapi_BufferId id, uint32_t flags) try {
    warnUnrecorded();
    if (!data || size == 0 || id == 0 || (flags & ~REMIXAPI_BUFFER_FLAG_IMMUTABLE) != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    {
      std::lock_guard lock { s_mutex };
      if (s_buffers.count(id) != 0) {
        return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
      }
    }
    // The copy step of CreateMeshFromBuffers reads it on the GPU, so it stays in host memory.
    ApiBuffer created;
    created.buffer = createApiBuffer(*remixDevice->GetDXVKDevice(), size, 0,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                                     "Remix API host buffer");
    if (created.buffer == nullptr || created.buffer->mapPtr(0) == nullptr) {
      return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
    }
    std::memcpy(created.buffer->mapPtr(0), data, size);
    created.size = size;
    created.cpuReadable = true;
    std::lock_guard lock { s_mutex };
    if (!s_buffers.emplace(id, std::move(created)).second) {
      return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateBufferFromData")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ImportD3D11Buffer(
      void* d3d11Buffer, remixapi_BufferId id, uint32_t flags) try {
    warnUnrecorded();
    constexpr uint32_t kBothFlags = REMIXAPI_BUFFER_FLAG_IMMUTABLE | REMIXAPI_BUFFER_FLAG_HOST_WRITES;
    if (!d3d11Buffer || id == 0 || (flags & ~kBothFlags) != 0 || (flags & kBothFlags) == kBothFlags) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    dxvk::RemixApiHostBuffer resolved;
    const bool allowDynamic = (flags & REMIXAPI_BUFFER_FLAG_HOST_WRITES) != 0;
    const remixapi_ErrorCode status = remixDevice->resolveD3D11Buffer(d3d11Buffer, allowDynamic, resolved);
    if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
      return status;
    }
    std::lock_guard lock { s_mutex };
    if (!s_buffers.emplace(id, ApiBuffer { std::move(resolved.buffer), resolved.size }).second) {
      return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("ImportD3D11Buffer")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ImportD3D9Buffer(
      void* d3d9Buffer, remixapi_BufferId id, uint32_t flags) try {
    warnUnrecorded();
    constexpr uint32_t kBothFlags = REMIXAPI_BUFFER_FLAG_IMMUTABLE | REMIXAPI_BUFFER_FLAG_HOST_WRITES;
    if (!d3d9Buffer || id == 0 || (flags & ~kBothFlags) != 0 || (flags & kBothFlags) == kBothFlags) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    {
      std::lock_guard lock { s_mutex };
      if (s_buffers.count(id) != 0) {
        return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
      }
    }
    dxvk::RemixApiHostBuffer resolved;
    const remixapi_ErrorCode status = remixDevice->resolveD3D9Buffer(d3d9Buffer, resolved);
    if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
      return status;
    }
    ApiBuffer imported;
    imported.buffer = std::move(resolved.buffer);
    imported.size = resolved.size;
    imported.hostSource = std::move(resolved.source);
    std::lock_guard lock { s_mutex };
    if (!s_buffers.emplace(id, std::move(imported)).second) {
      return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("ImportD3D9Buffer")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ReleaseBuffer(remixapi_BufferId id) try {
    std::lock_guard lock { s_mutex };
    if (s_buffers.erase(id) == 0) {
      countInput(dxvk::SceneInput::UnknownBuffer);
      return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("ReleaseBuffer")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateMeshFromBuffers(
      const remixapi_MeshDescInfo* info, remixapi_MeshHandle* out_handle) try {
    warnUnrecorded();
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO || info->hash == 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if ((info->flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0) {
      bool unknown = false;
      remixapi_discovery::forEachChained(info->pNext, [&unknown](remixapi_StructType sType) {
        unknown |= remixapi_discovery::runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, sType) == 0;
      });
      if (unknown) {
        return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
      }
    } else {
      s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, info->pNext);
    }
    static_assert(sizeof(remixapi_MeshHandle) == sizeof(info->hash));
    const auto handle = reinterpret_cast<remixapi_MeshHandle>(info->hash);
    SceneConventions conventions;
    {
      std::lock_guard lock { s_mutex };
      if (s_liveMeshHandles.count(handle) != 0) {
        countInput(dxvk::SceneInput::LiveMesh);
        return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
      }
      conventions = s_conventions;
    }

    // An updatable mesh stays shared with s_updatableMeshes. Any other mesh lives only until the command stream built it.
    auto mesh = std::make_shared<BufferMesh>();
    mesh->handle = handle;
    dxvk::SceneInput reason = dxvk::SceneInput::Count;
    const remixapi_ErrorCode status = checkBufferMesh(*info, conventions, *mesh, reason);
    if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
      countInput(reason);
      return status;
    }
    allocateBufferMesh(*remixDevice->GetDXVKDevice(), *mesh);

    emitAssetKey(remixDevice, info->pNext, info->hash, true, true);
    std::lock_guard lock { s_mutex };
    if (!s_liveMeshHandles.insert(handle).second) {
      countInput(dxvk::SceneInput::LiveMesh);
      return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
    }
    dxvk::RollbackGuard undoRegistration { [handle]() {
      s_liveMeshHandles.erase(handle);
      s_updatableMeshes.erase(handle);
      s_updatableMeshSources.erase(handle);
      if (s_deformingMeshes.erase(handle) != 0) {
        s_deformingMeshCount.fetch_sub(1, std::memory_order_relaxed);
      }
    } };
    // The D3D9 buffers among the sources upload the host's pending writes before the copies read them.
    std::vector<std::shared_ptr<dxvk::RemixApiBufferSource>> sources = meshSources(*info);
    for (const std::shared_ptr<dxvk::RemixApiBufferSource>& source : sources) {
      source->flushWrites();
    }
    if (mesh->updatable) {
      s_updatableMeshes[handle] = mesh;
      if (!sources.empty()) {
        s_updatableMeshSources[handle] = std::move(sources);
      }
    }
    if (mesh->deforming && s_deformingMeshes.insert(handle).second) {
      s_deformingMeshCount.fetch_add(1, std::memory_order_relaxed);
    }
    auto devLock = remixDevice->LockDevice();
    remixDevice->EmitCs([cDevice = remixDevice, cMesh = std::move(mesh)](dxvk::DxvkContext* ctx) {
      // The host's initial buffer uploads must be submitted before the copies read them.
      cDevice->flushDeferredUploads();
      buildBufferMesh(ctx, *cMesh);
    });
    undoRegistration.commit();
    s_vnextContentMade = true;
    *out_handle = handle;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateMeshFromBuffers")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateHostBuffer(
      uint64_t size, remixapi_BufferId id, uint32_t flags, void** out_mapped) try {
    warnUnrecorded();
    if (!out_mapped || size == 0 || id == 0 || flags != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    *out_mapped = nullptr;
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    {
      std::lock_guard lock { s_mutex };
      if (s_buffers.count(id) != 0) {
        return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
      }
    }
    // The host writes plain memory. BufferWritten copies its ranges into the device-local buffer that meshes read, in
    // command stream order, so the GPU never reads memory while the host writes it.
    ApiBuffer created;
    created.hostMemory = std::make_unique<uint8_t[]>(size_t(size));
    created.buffer = createApiBuffer(*remixDevice->GetDXVKDevice(), size, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                     "Remix API host-written buffer");
    if (created.buffer == nullptr) {
      return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
    }
    created.size = size;
    void* mapped = created.hostMemory.get();
    const dxvk::Rc<dxvk::DxvkBuffer> deviceBuffer = created.buffer;
    std::lock_guard lock { s_mutex };
    if (!s_buffers.emplace(id, std::move(created)).second) {
      return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
    }
    dxvk::RollbackGuard undoRegistration { [id]() { s_buffers.erase(id); } };
    auto devLock = remixDevice->LockDevice();
    remixDevice->EmitCs([cBuffer = deviceBuffer](dxvk::DxvkContext* ctx) {
      ctx->clearBuffer(cBuffer, 0, cBuffer->info().size, 0u);
    });
    undoRegistration.commit();
    *out_mapped = mapped;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("CreateHostBuffer")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_BufferWritten(
      remixapi_BufferId id, uint64_t offset, uint64_t size) try {
    warnUnrecorded();
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    // The range is copied into a staging buffer here, so the host may write the memory again on return. The copy and
    // the emit happen under one hold of s_mutex, so a ReleaseBuffer on another thread cannot free the memory between.
    std::lock_guard lock { s_mutex };
    const auto found = s_buffers.find(id);
    if (found == s_buffers.end()) {
      countInput(dxvk::SceneInput::UnknownBuffer);
      return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
    }
    const ApiBuffer& buffer = found->second;
    if (buffer.hostMemory == nullptr || offset > buffer.size) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const uint64_t bytes = size != 0 ? size : buffer.size - offset;
    if (bytes == 0 || bytes > buffer.size - offset) {
      countInput(dxvk::SceneInput::BufferRange);
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    dxvk::Rc<dxvk::DxvkBuffer> staging = createApiBuffer(*remixDevice->GetDXVKDevice(), bytes, 0,
                                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                                                         "Remix API host-written buffer staging");
    if (staging == nullptr || staging->mapPtr(0) == nullptr) {
      return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
    }
    std::memcpy(staging->mapPtr(0), buffer.hostMemory.get() + offset, size_t(bytes));
    auto devLock = remixDevice->LockDevice();
    remixDevice->EmitCs([cBuffer = buffer.buffer, cStaging = std::move(staging), cOffset = offset,
                         cSize = bytes](dxvk::DxvkContext* ctx) {
      ctx->copyBuffer(cBuffer, cOffset, cStaging, 0, cSize);
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("BufferWritten")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateMeshFromBuffers(
      remixapi_MeshHandle mesh, const remixapi_MeshUpdateInfo* info) try {
    warnUnrecorded();
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (!mesh || !info || info->sType != REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO ||
        (info->flags & ~REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if ((info->flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0) {
      bool unknown = false;
      remixapi_discovery::forEachChained(info->pNext, [&unknown](remixapi_StructType sType) {
        unknown |= remixapi_discovery::runtimeStructRevision(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, sType) == 0;
      });
      if (unknown) {
        return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
      }
    } else {
      s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, info->pNext);
    }

    std::lock_guard lock { s_mutex };
    const auto found = s_updatableMeshes.find(mesh);
    if (found == s_updatableMeshes.end()) {
      if (s_liveMeshHandles.count(mesh) != 0) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      countInput(dxvk::SceneInput::UnknownMesh);
      return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
    }
    // The submesh descriptions never change after the create, so this thread may read them.
    const std::vector<BufferMeshSurface>& surfaces = found->second->surfaces;
    if (info->submesh != UINT32_MAX && info->submesh >= surfaces.size()) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (info->vertexCount != 0) {
      const uint64_t first = info->firstVertex;
      const uint64_t end = first + info->vertexCount;
      uint64_t lo = UINT64_MAX;
      uint64_t hi = 0;
      for (uint32_t i = 0; i < uint32_t(surfaces.size()); ++i) {
        if (info->submesh == UINT32_MAX || info->submesh == i) {
          lo = std::min<uint64_t>(lo, surfaces[i].desc.firstVertex);
          hi = std::max<uint64_t>(hi, uint64_t(surfaces[i].desc.firstVertex) + surfaces[i].desc.vertexCount);
        }
      }
      if (first < lo || end > hi) {
        countInput(dxvk::SceneInput::BufferRange);
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    flushMeshSources({ found->second });
    auto devLock = remixDevice->LockDevice();
    remixDevice->EmitCs([cDevice = remixDevice, cMesh = found->second, cSubmesh = info->submesh,
                         cFirst = info->firstVertex, cCount = info->vertexCount](dxvk::DxvkContext* ctx) {
      cDevice->flushDeferredUploads();
      rereadBufferMesh(ctx, *cMesh, cSubmesh, cFirst, cCount);
    });
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("UpdateMeshFromBuffers")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetSceneConventions(const remixapi_SceneConventionsInfo* info) try {
    warnUnrecorded();
    constexpr uint32_t kKnownFlags = REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD | REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW |
                                     REMIXAPI_VNEXT_FLAG_STRICT_CHAIN;
    if (!info || info->sType != REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO || (info->flags & ~kKnownFlags) != 0 ||
        boneMatrixBytes(info->matrixLayout) == 0 || info->uvOrigin > REMIXAPI_UV_ORIGIN_BOTTOM_LEFT) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if ((info->flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0) {
      if (chainHasUnknown(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, info->pNext)) {
        return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
      }
    } else {
      s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, info->pNext);
    }
    const bool convertWorld = (info->flags & REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD) != 0;
    if (convertWorld && (!std::isfinite(info->unitsPerMeter) || info->unitsPerMeter < 0.f)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (!tryAsDxvk()) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    SceneConventions declared;
    declared.declared = true;
    declared.matrixLayout = info->matrixLayout;
    declared.frontFace = (info->flags & REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW) != 0
      ? VK_FRONT_FACE_COUNTER_CLOCKWISE
      : VK_FRONT_FACE_CLOCKWISE;
    declared.uvBottomLeft = info->uvOrigin == REMIXAPI_UV_ORIGIN_BOTTOM_LEFT;
    float scale = 1.f;
    if (convertWorld) {
      // rtx.sceneScale is the world units in one centimeter, so the runtime's world has 100 * sceneScale units per meter.
      const float runtimeUnitsPerMeter = 100.f * dxvk::RtxOptions::sceneScale();
      if (info->unitsPerMeter > 0.f && std::isfinite(runtimeUnitsPerMeter) && runtimeUnitsPerMeter > 0.f) {
        scale = runtimeUnitsPerMeter / info->unitsPerMeter;
      }
      declared.worldToRuntime = worldToRuntime(info->zUp != 0, info->leftHanded != 0, scale);
    }
    {
      std::lock_guard lock { s_mutex };
      if (s_conventions.declared || s_vnextContentMade) {
        return REMIXAPI_ERROR_CODE_ALREADY_EXISTS;
      }
      s_conventions = declared;
    }
    dxvk::Logger::info(dxvk::str::format(
      "[RemixApi] Scene conventions: matrix layout ", info->matrixLayout,
      ", front face ", declared.frontFace == VK_FRONT_FACE_COUNTER_CLOCKWISE ? "counter-clockwise" : "clockwise",
      ", texture origin ", declared.uvBottomLeft ? "bottom left" : "top left",
      convertWorld ? ", world converted from " : ", world as the runtime's",
      convertWorld ? (info->zUp != 0 ? "Z up, " : "Y up, ") : "",
      convertWorld ? (info->leftHanded != 0 ? "left-handed, scale " : "right-handed, scale ") : "",
      convertWorld ? std::to_string(scale) : std::string()));
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("SetSceneConventions")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DescribeInstances(
      const remixapi_InstanceDescInfo* infos, uint32_t count) try {
    warnUnrecorded();
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!infos) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const SceneConventions conventions = currentConventions();
    // A batched CreateMesh must be registered before an instance names it.
    flushPendingMeshes(remixDevice);

    // Every description is converted and checked before any of them is described.
    std::vector<VNextDescription> described(count);
    std::vector<dxvk::frontend::PreparedInstance> prepared(count);
    for (uint32_t i = 0; i < count; ++i) {
      const remixapi_ErrorCode status = toVNextDescription(infos[i], conventions, described[i]);
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        return status;
      }
      prepared[i] = dxvk::frontend::prepareInstance(dxvk::frontend::SceneInstanceDesc(described[i].desc));
      if (!prepared[i]) {
        countInput(prepared[i].input());
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    for (uint32_t i = 0; i < count; ++i) {
      if ((infos[i].flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) == 0) {
        s_ignoredStructs.noteRuntimeChain(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, infos[i].pNext);
      }
    }

    std::vector<dxvk::scene::SceneCommand> commands;
    commands.reserve(size_t(count) * 3);
    // What each description replaced. The undo runs backwards, because an id can be described twice.
    struct Replaced {
      uint64_t id;
      bool live;
      VNextInstance entry;
    };
    std::vector<Replaced> replaced;
    replaced.reserve(count);
    std::lock_guard lock { s_mutex };
    dxvk::RollbackGuard undoDescriptions { [&replaced]() {
      for (auto it = replaced.rbegin(); it != replaced.rend(); ++it) {
        if (it->live) {
          s_vnextInstances[it->id] = std::move(it->entry);
        } else {
          s_vnextInstances.erase(it->id);
        }
      }
    } };
    for (uint32_t i = 0; i < count; ++i) {
      VNextDescription& d = described[i];
      const auto found = s_vnextInstances.find(d.id);
      const bool live = found != s_vnextInstances.end();
      // Another engine object under a live id starts over under a new handle, unless it continues the old one's history.
      const bool otherObject = live && d.identified && found->second.identified &&
                               (d.engineObject != found->second.engineObject || d.generation != found->second.generation);
      VNextInstance& entry = live ? found->second : s_vnextInstances[d.id];
      const bool wasVisible = entry.visible;
      // The move leaves the entry's handle, identity and visibility readable. The description is replaced below.
      replaced.push_back({ d.id, live, std::move(entry) });
      if (!live || (otherObject && !d.inheritHistory)) {
        if (live) {
          commands.push_back(sceneDestroy(entry.handle));
        }
        entry.handle = ++s_lastVNextInstanceHandle;
        commands.push_back(sceneDescribe(dxvk::scene::SceneCommand::Type::Create, entry.handle, std::move(prepared[i])));
        if (!d.visible) {
          commands.push_back(sceneUpdate(entry.handle, REMIXAPI_RETAINED_UPDATE_VISIBILITY, dxvk::Matrix4(), false));
        }
      } else {
        commands.push_back(sceneDescribe(dxvk::scene::SceneCommand::Type::Describe, entry.handle, std::move(prepared[i])));
        if (d.visible != wasVisible) {
          commands.push_back(sceneUpdate(entry.handle, REMIXAPI_RETAINED_UPDATE_VISIBILITY, dxvk::Matrix4(), d.visible));
        }
      }
      if (d.identified) {
        entry.identified = true;
        entry.engineObject = d.engineObject;
        entry.generation = d.generation;
      }
      entry.visible = d.visible;
      entry.desc = std::move(d.desc);
      entry.stream = d.stream;
    }
    pushSceneCommands(remixDevice, std::move(commands));
    undoDescriptions.commit();
    s_vnextContentMade = true;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DescribeInstances")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateInstances(
      const remixapi_InstanceUpdate* updates, uint32_t count) try {
    warnUnrecorded();
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!updates) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    constexpr uint32_t kInPlace = REMIXAPI_INSTANCE_UPDATE_TRANSFORM | REMIXAPI_INSTANCE_UPDATE_VISIBILITY;
    constexpr uint32_t kRebuild = REMIXAPI_INSTANCE_UPDATE_MATERIAL | REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM |
                                  REMIXAPI_INSTANCE_UPDATE_CATEGORIES | REMIXAPI_INSTANCE_UPDATE_STREAM |
                                  REMIXAPI_INSTANCE_UPDATE_TINT;
    // The tint bit was reserved before 1.6, so older callers keep its rejection.
    const uint32_t known = s_apiVersion >= REMIXAPI_VERSION_MAKE(1, 6, 0) ? (kInPlace | kRebuild)
                                                                          : (kInPlace | (kRebuild & ~REMIXAPI_INSTANCE_UPDATE_TINT));
    const SceneConventions conventions = currentConventions();
    const uint32_t transformFloats = vnextTransformFloats(conventions);
    for (uint32_t i = 0; i < count; ++i) {
      const remixapi_InstanceUpdate& u = updates[i];
      if (u.id == 0 || (u.flags & ~known) != 0 || u._reserved != 0) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_TINT) != 0 && !tintFinite(u.tint)) {
        countInput(dxvk::SceneInput::Data);
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_TRANSFORM) != 0 && !finiteFloats(u.transform, transformFloats)) {
        countInput(dxvk::SceneInput::Transform);
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }

    // The changes are staged per instance and kept only when every update is valid. A later update of an id in the
    // same call sees the earlier ones.
    struct Staged {
      dxvk::frontend::SceneInstanceDesc desc;
      bool visible = true;
    };
    std::unordered_map<uint64_t, Staged> staged;
    std::vector<dxvk::scene::SceneCommand> commands;
    commands.reserve(count);
    std::lock_guard lock { s_mutex };
    for (uint32_t i = 0; i < count; ++i) {
      const remixapi_InstanceUpdate& u = updates[i];
      const auto found = s_vnextInstances.find(u.id);
      if (found == s_vnextInstances.end()) {
        countInput(dxvk::SceneInput::UnknownInstance);
        return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
      }
      const VNextInstance& entry = found->second;
      const auto [it, first] = staged.try_emplace(u.id);
      Staged& s = it->second;
      if (first) {
        s.desc = entry.desc;
        s.visible = entry.visible;
      }
      const bool wasVisible = s.visible;
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_TRANSFORM) != 0) {
        s.desc.objectToWorld = vnextTransform(u.transform, conventions);
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_VISIBILITY) != 0) {
        s.visible = u.visible != 0;
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_MATERIAL) != 0) {
        s.desc.materialOverride = u.material;
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM) != 0) {
        s.desc.textureTransform = vnextTextureTransform(u.textureTransform);
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_TINT) != 0) {
        s.desc.tint = instanceTint(u.tint);
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_CATEGORIES) != 0) {
        s.desc.cameraView = convert::categoryToCameraView(u.categoryFlags);
        s.desc.categories = convert::toRtCategories(u.categoryFlags).raw();
      }
      if ((u.flags & REMIXAPI_INSTANCE_UPDATE_STREAM) != 0) {
        if (!entry.stream.has_value()) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        dxvk::SceneInput reason = dxvk::SceneInput::Count;
        const remixapi_ErrorCode status = readInstanceStream(*entry.stream, s.desc.gpuInstancing, reason);
        if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
          countInput(reason);
          return status;
        }
      }
      if ((u.flags & kRebuild) != 0) {
        dxvk::frontend::PreparedInstance prepared = dxvk::frontend::prepareInstance(dxvk::frontend::SceneInstanceDesc(s.desc));
        if (!prepared) {
          countInput(prepared.input());
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        commands.push_back(sceneDescribe(dxvk::scene::SceneCommand::Type::Describe, entry.handle, std::move(prepared)));
        if (s.visible != wasVisible) {
          commands.push_back(sceneUpdate(entry.handle, REMIXAPI_RETAINED_UPDATE_VISIBILITY, dxvk::Matrix4(), s.visible));
        }
      } else {
        uint32_t sceneFlags = 0;
        sceneFlags |= (u.flags & REMIXAPI_INSTANCE_UPDATE_TRANSFORM) != 0 ? REMIXAPI_RETAINED_UPDATE_TRANSFORM : 0u;
        sceneFlags |= (u.flags & REMIXAPI_INSTANCE_UPDATE_VISIBILITY) != 0 ? REMIXAPI_RETAINED_UPDATE_VISIBILITY : 0u;
        if (sceneFlags != 0) {
          commands.push_back(sceneUpdate(entry.handle, sceneFlags, s.desc.objectToWorld, s.visible));
        }
      }
    }
    if (!commands.empty()) {
      pushSceneCommands(remixDevice, std::move(commands));
    }
    // The commands are queued first, so a failure leaves the entries as the scene has them.
    for (auto& [id, s] : staged) {
      VNextInstance& entry = s_vnextInstances[id];
      entry.desc = std::move(s.desc);
      entry.visible = s.visible;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("UpdateInstances")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyInstances(const uint64_t* ids, uint32_t count) try {
    warnUnrecorded();
    dxvk::RemixApiDevice* remixDevice = tryAsDxvk();
    if (!remixDevice) {
      return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
    }
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!ids) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    std::vector<dxvk::scene::SceneCommand> commands;
    commands.reserve(count);
    std::vector<decltype(s_vnextInstances)::node_type> removed;
    removed.reserve(count);
    bool unknown = false;
    std::lock_guard lock { s_mutex };
    dxvk::RollbackGuard undoRemoval { [&removed]() {
      for (auto& node : removed) {
        s_vnextInstances.insert(std::move(node));
      }
    } };
    for (uint32_t i = 0; i < count; ++i) {
      const auto found = s_vnextInstances.find(ids[i]);
      if (found == s_vnextInstances.end()) {
        countInput(dxvk::SceneInput::UnknownInstance);
        unknown = true;
        continue;
      }
      commands.push_back(sceneDestroy(found->second.handle));
      removed.push_back(s_vnextInstances.extract(found));
    }
    if (!commands.empty()) {
      pushSceneCommands(remixDevice, std::move(commands));
    }
    undoRemoval.commit();
    return unknown ? REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT : REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("DestroyInstances")

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_InitializeLibrary(const remixapi_InitializeLibraryInfo* info,
                                                                       remixapi_Interface* out_result) try {
    if (!info || info->sType != REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (!out_result) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (!isVersionCompatible(info->version)) {
      return REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION;
    }
    s_apiVersion = info->version;
    dxvk::ApiRecorder::onInitializeLibrary(info->version);

    auto interf = remixapi_Interface {};
    {
      // Upstream vtable slots
      interf.Shutdown = remixapi_Shutdown;
      interf.Present = remixapi_Present;
      interf.CreateMaterial = remixapi_CreateMaterial;
      interf.DestroyMaterial = remixapi_DestroyMaterial;
      interf.CreateMesh = remixapi_CreateMesh;
      interf.DestroyMesh = remixapi_DestroyMesh;
      interf.SetupCamera = remixapi_SetupCamera;
      interf.SetCameraMediumMaterial = remixapi_SetCameraMediumMaterial;
      interf.DrawInstance = remixapi_DrawInstance;
      interf.CreateLight = remixapi_CreateLight;
      interf.DestroyLight = remixapi_DestroyLight;
      interf.DrawLightInstance = remixapi_DrawLightInstance;
      interf.SetConfigVariable = remixapi_SetConfigVariable;
      interf.dxvk_SetDefaultOutput = remixapi_dxvk_SetDefaultOutput;
      interf.pick_RequestObjectPicking = remixapi_pick_RequestObjectPicking;
      interf.pick_HighlightObjects = remixapi_pick_HighlightObjects;
      // Vtable slots whose functions are in the anonymous namespace, so they are assigned here where they are visible.
      interf.CreateMeshBatched = remixapi_CreateMeshBatched;
      interf.AddTextureHash = remixapi_AddTextureHash;
      interf.RemoveTextureHash = remixapi_RemoveTextureHash;
      interf.CreateTexture = remixapi_CreateTexture;
      interf.DestroyTexture = remixapi_DestroyTexture;
      interf.GetUIState = remixapi_GetUIState;
      interf.SetUIState = remixapi_SetUIState;
      interf.DrawScreenOverlay = remixapi_DrawScreenOverlay;
      interf.CreateLightBatched = remixapi_CreateLightBatched;
      interf.SetGameValue = remixapi_SetGameValue;
      interf.RequestVramCompaction = remixapi_RequestVramCompaction;
      interf.GetVramStats = remixapi_GetVramStats;
      interf.RequestTextureVramFree = remixapi_RequestTextureVramFree;
      interf.GetGameValue = remixapi_GetGameValue;
      interf.QueryStructSupport = remixapi_QueryStructSupport;
      interf.TakeIgnoredStructs = remixapi_TakeIgnoredStructs;
      interf.QueryFormatSupport = remixapi_QueryFormatSupport;
      interf.CreateBufferFromData = remixapi_CreateBufferFromData;
      interf.ImportD3D11Buffer = remixapi_ImportD3D11Buffer;
      interf.ReleaseBuffer = remixapi_ReleaseBuffer;
      interf.CreateMeshFromBuffers = remixapi_CreateMeshFromBuffers;
      interf.CreateHostBuffer = remixapi_CreateHostBuffer;
      interf.BufferWritten = remixapi_BufferWritten;
      interf.UpdateMeshFromBuffers = remixapi_UpdateMeshFromBuffers;
      interf.SetSceneConventions = remixapi_SetSceneConventions;
      interf.DescribeInstances = remixapi_DescribeInstances;
      interf.UpdateInstances = remixapi_UpdateInstances;
      interf.DestroyInstances = remixapi_DestroyInstances;
      interf.ImportD3D9Buffer = remixapi_ImportD3D9Buffer;
      interf.SetDistortionVolumes = remixapi_SetDistortionVolumes;
      interf.DrawParticleBatch = remixapi_DrawParticleBatch;
      // The extern "C" vtable slots.
      dxvk::fork_hooks::remixApiVtableInit(interf);
      // Startup and the D3D9 device's slots.
      dxvk::remix_api::fillDeviceEntries(interf);
    }
    static_assert(sizeof(interf) == 472, "Add/remove function registration");

    // Older clients allocate a shorter interface, so only the prefix they know is written.
    std::memcpy(out_result, &interf, remixapi_version::clientInterfaceSize(info->version));
    return REMIXAPI_ERROR_CODE_SUCCESS;
  } REMIXAPI_CATCH("InitializeLibrary")

}

namespace dxvk {
  namespace remix_api {

    RemixApiDevice* registeredDevice() {
      return tryAsDxvk();
    }

    remixapi_ErrorCode reportFailedCall(const char* function) noexcept {
      // Writing the log line allocates, which can fail as well when the host is out of memory.
      try {
        std::string reason = "unknown exception";
        try {
          throw;
        } catch (const DxvkError& e) {
          reason = e.message();
        } catch (const std::bad_alloc&) {
          reason = "out of memory";
        } catch (const std::exception& e) {
          reason = e.what();
        } catch (...) {
        }
        Logger::err(str::format("[RemixAPI] ", function, " failed: ", reason));
      } catch (...) {
      }
      return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
    }

    void registerDevice(std::unique_ptr<RemixApiDevice> device, uint32_t outputWidth, uint32_t outputHeight) {
      {
        // A new device starts with no registered meshes or materials. Forgetting live handles is always
        // safe: the worst case is a repeated create that runs in full.
        std::lock_guard lock { s_mutex };
        s_liveMeshHandles.clear();
        s_meshBones.clear();
        s_refreshSlots.clear();
        s_liveMaterials.clear();
        fork_hooks::forgetApiTextures();
        s_buffers.clear();
        s_updatableMeshSources.clear();
        s_vnextInstances.clear();
      }
      s_dxvkDevice = std::move(device);
      g_dxvkDeviceNative = s_dxvkDevice->GetDXVKDevice().ptr();
      ApiRecorder::onDeviceRegistered(false, outputWidth, outputHeight);
    }

    void applyStartupInfo(const remixapi_StartupInfo& info) {
      g_allowSrgbConversionForOutput = !info.disableSrgbConversionForOutput;
      g_allowMappingLegacyHashToObjectPickingValue = !info.editorModeEnabled;
      g_remixApiEditorModeEnabled = info.editorModeEnabled;

      // An editor host (HdRemix) starts with slightly different settings.
      if (info.editorModeEnabled) {
        const_cast<LightManager::FallbackLightMode&>(LightManager::fallbackLightMode()) = LightManager::FallbackLightMode::Never;
        const_cast<bool&>(DxvkPostFx::desaturateOthersOnHighlight()) = false;
        const_cast<bool&>(RtxOptions::showUICursor()) = false;
      }
    }

    remixapi_ErrorCode copyRenderingOutput(RemixApiDevice& device, remixapi_dxvk_CopyRenderingOutputType type,
                                           Rc<DxvkImage> dest, Rc<DxvkImageView> destView,
                                           const std::function<Rc<DxvkImage>()>& backbuffer) {
      if (type == REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_OBJECT_PICKING) {
        // suppress resource clean up
        if (!g_forceKeepObjectPickingImage) {
          g_forceKeepObjectPickingImage = true;
          return REMIXAPI_ERROR_CODE_SUCCESS;
        }
      }

#pragma warning(push)
#pragma warning(error : 4061) // all switch cases must be handled explicitly

      switch (type) {
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_FINAL_COLOR:
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_DEPTH:
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_NORMALS:
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_OBJECT_PICKING:
        break;
      case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_GUI:
        if (!ImGUI::enableExternalPresenter()) {
          return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        }
        break;
      default:
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }

      std::lock_guard lock { s_mutex };

      // Pass in the backbuffer incase we need it
      Rc<DxvkImage> backbuffer0 = backbuffer();

      device.EmitCs([cDest = std::move(dest),
                     cDestView = std::move(destView),
                     cBackbuffer = std::move(backbuffer0),
                     type = type] (DxvkContext* dxvkCtx) {
        auto* ctx = static_cast<RtxContext*>(dxvkCtx);

        Resources& resourceManager = ctx->getCommonObjects()->getResources();
        const Resources::RaytracingOutput& rtOutput = resourceManager.getRaytracingOutput();

        Rc<DxvkImage> srcImage = nullptr;
        switch (type) {
        case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_FINAL_COLOR:
          srcImage = cBackbuffer;
          break;
        case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_DEPTH:
          srcImage = rtOutput.m_primaryDepth.image;
          break;
        case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_NORMALS:
          srcImage = rtOutput.m_primaryWorldShadingNormal.image;
          break;
        case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_OBJECT_PICKING:
          srcImage = rtOutput.m_primaryObjectPicking.image;
          break;
        case REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_GUI: {
          DxvkRenderTargets renderTargets;
          renderTargets.color[0].view = cDestView;
          renderTargets.color[0].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
          ctx->bindRenderTargets(renderTargets);
          ctx->getCommonObjects()->getImgui().render(ctx, { cDestView->imageInfo().extent.width, cDestView->imageInfo().extent.height });

          break;
        }
        default:
          assert(!"unexpected remixapi_dxvk_CopyRenderingOutputType value");
          return;
        }

        if (srcImage.ptr()) {
          RtxContext::blitImageHelper(ctx, srcImage, cDest, VkFilter::VK_FILTER_NEAREST);
        }
      });

#pragma warning(pop)

      return REMIXAPI_ERROR_CODE_SUCCESS;
    }

    remixapi_ErrorCode registerHostDevice(const std::function<std::unique_ptr<RemixApiDevice>()>& create) {
      std::lock_guard lock { s_mutex };
      if (s_dxvkDevice) {
        return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
      }
      s_liveMeshHandles.clear();
      s_meshBones.clear();
      s_liveMaterials.clear();
      dxvk::fork_hooks::forgetApiTextures();
      s_buffers.clear();
      s_refreshSlots.clear();
      s_updatableMeshSources.clear();
      s_vnextInstances.clear();
      s_dxvkDevice = create();
      g_dxvkDeviceNative = s_dxvkDevice->GetDXVKDevice().ptr();
      ApiRecorder::onDeviceRegistered(true, 0, 0);
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }

    remixapi_ErrorCode renderFrame(const std::function<void()>& render) {
      const remixapi_ErrorCode status = remixapi_AutoInstancePersistentLights();
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        return status;
      }
      fork_hooks::presentEndSceneDispatch();
      {
        std::lock_guard lock { s_mutex };
        render();
      }
      fork_hooks::presentCallbackDispatch();
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }

    remixapi_ErrorCode drawScreenOverlay(RemixApiDevice& device, const remixapi_ScreenOverlayLayerD3D11* layers,
                                         uint32_t count, const float* alphaCutoffs,
                                         const std::function<Rc<DxvkImage>(void*)>& resolve) {
      if (count > REMIXAPI_SCREEN_OVERLAY_MAX_LAYERS || (count != 0 && !layers)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      // Layers stay composited until replaced, so a refusal must also drop the
      // current set or a host falling back to the CPU path would see both.
      static bool s_gpuOverlayLive = false;
      auto submit = [&device](std::vector<RtxContext::GpuScreenOverlaySource>&& sources) {
        std::lock_guard lock { s_mutex };
        auto devLock = device.LockDevice();
        s_gpuOverlayLive = !sources.empty();
        device.EmitCs([cSources = std::move(sources)](DxvkContext* ctx) mutable {
          static_cast<RtxContext*>(ctx)->setGpuScreenOverlayLayers(std::move(cSources));
        });
      };
      if (!RtxOptions::enableGpuScreenOverlay()) {
        if (s_gpuOverlayLive) {
          submit({});
        }
        return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
      }

      std::vector<RtxContext::GpuScreenOverlaySource> sources;
      sources.reserve(count);
      for (uint32_t i = 0; i < count; ++i) {
        const auto& layer = layers[i];
        if (!std::isfinite(layer.opacity)) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        Rc<DxvkImage> image = resolve(layer.texture2D);
        if (image == nullptr) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        RtxContext::GpuScreenOverlaySource source;
        source.image = std::move(image);
        source.flags = (layer.flags & REMIXAPI_SCREEN_OVERLAY_LAYER_PREMULTIPLIED)
          ? SCREEN_OVERLAY_FLAG_PREMULTIPLIED : 0u;
        source.opacity = std::clamp(layer.opacity, 0.0f, 1.0f);
        bool fullRect = !(layer.rect[2] > 0.0f) || !(layer.rect[3] > 0.0f);
        for (float v : layer.rect) {
          fullRect = fullRect || !std::isfinite(v);
        }
        if (!fullRect) {
          std::copy(std::begin(layer.rect), std::end(layer.rect), std::begin(source.rect));
        }
        if (alphaCutoffs) {
          const float cutoff = alphaCutoffs[i];
          source.alphaCutoff = std::isfinite(cutoff) ? std::clamp(cutoff, 0.0f, 1.0f) : 0.0f;
        }
        sources.push_back(std::move(source));
      }
      submit(std::move(sources));
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }

    remixapi_ErrorCode importTexture(const RemixApiImportSource* source, uint64_t hash, uint32_t encoding,
                                     bool replaceOnly, remixapi_TextureHandle* out_handle) {
      if (!out_handle) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      *out_handle = nullptr;
      if (!source || !hash || encoding > REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_GREEN) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      const auto hostEncoding = static_cast<dxvk::HostTextureEncoding>(encoding);
      auto remixDevice = tryAsDxvk();
      if (!remixDevice) {
        return REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;
      }
      const RemixApiImportSource* prepared = source;
      if (prepared->device != remixDevice->GetDXVKDevice()) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
      try {
        const auto& srcView = prepared->view;
        const auto srcImage = srcView->image();

        // Mips larger than the host's cap (PrepareD3D11TextureEx) or
        // rtx.hostImport.maxCopiedTextureDimension, whichever is smaller, are
        // left out. The game keeps its own full chain either way.
        uint32_t maxDimension = prepared->maxDimension;
        const int optionCap = dxvk::RtxOptions::HostImport::maxCopiedTextureDimension();
        if (optionCap > 0 && (maxDimension == 0 || uint32_t(optionCap) < maxDimension)) {
          maxDimension = uint32_t(optionCap);
        }
        uint32_t firstMip = 0;
        if (maxDimension > 0) {
          while (firstMip + 1 < srcView->info().numLevels) {
            const VkExtent3D extent = srcImage->mipLevelExtent(srcView->info().minLevel + firstMip);
            if (std::max(extent.width, extent.height) <= maxDimension) {
              break;
            }
            ++firstMip;
          }
        }

        const bool recordCopy = dxvk::ApiRecorder::forcesImportCopy();
        const bool shareImmutable = !recordCopy && prepared->immutable && dxvk::RtxOptions::HostImport::shareImmutableTextures();
        const bool shareDefault = !recordCopy && !prepared->immutable && prepared->hasHostTexture &&
          dxvk::RtxOptions::HostImport::shareDefaultTextures();
        if (shareImmutable || shareDefault) {
          // An IMMUTABLE image can never be written after its initial upload, so
          // the recycling hazard that forces the copy below cannot occur: a new
          // texture object always gets a new image. Sample the game's image in
          // place. The TextureRef (and the ImGui catalog) hold the view, and the
          // view holds the DxvkImage, so the game releasing its texture only
          // drops its own reference; the memory lives until DestroyTexture.
          // A capped import samples through a view that starts at the first mip
          // that fits; that saves no memory (the game owns the image) but keeps
          // what Remix samples the same as a capped copy would be.
          dxvk::Rc<dxvk::DxvkImageView> sharedView = srcView;
          if (firstMip > 0) {
            dxvk::DxvkImageViewCreateInfo viewInfo = srcView->info();
            viewInfo.minLevel += firstMip;
            viewInfo.numLevels -= firstMip;
            sharedView = remixDevice->GetDXVKDevice()->createImageView(srcImage, viewInfo);
          }
          std::lock_guard lock { s_mutex };
          auto devLock = remixDevice->LockDevice();
          //
          // A DEFAULT image can be rewritten -- a host may recycle texture objects
          // for new content -- so it is shared copy-on-write: the texture is marked,
          // and the first write through any context has Remix copy the image
          // (remixHostImportCopyOnWrite) before the write lands. Materials keep
          // the contents they were imported with, as with an up-front copy, and
          // an image the game never rewrites is never duplicated.
          s_hostImportStats.note(true, srcImage->memSize(), 0);
          remixDevice->EmitCs([view = std::move(sharedView), hash, hostEncoding, shareDefault, replaceOnly,
                               flushHost = prepared->initFlushDeferred ? remixDevice : nullptr](dxvk::DxvkContext* ctx) {
            if (flushHost) {
              // Prepare deferred this: the game's initial upload must be queued
              // before any submission that can sample the image.
              flushHost->flushDeferredUploads();
            }
            // Prepare queued the producer's upload ahead of this. It was recorded
            // with the image's own stages, which do not name compute or ray
            // tracing; the next frame opens with one memory barrier covering
            // every image imported since the last one.
            view->image()->addShaderReadStages(
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR);
            static_cast<dxvk::RtxContext*>(ctx)->requestImportedImageBarrier();
            registerImportedView(ctx, view, hash, hostEncoding, shareDefault, replaceOnly);
          });
          if (shareDefault) {
            // After the registration above is queued, so any write that sees
            // the mark is ordered after it on the CS thread.
            prepared->markShared();
          }
          if (prepared->hasHostTexture) {
            prepared->markImported();
          }
          *out_handle = reinterpret_cast<remixapi_TextureHandle>(hash);
          fork_hooks::noteImportedTexture(*out_handle);
          return REMIXAPI_ERROR_CODE_SUCCESS;
        }

        // Otherwise Remix takes its own GPU copy rather than sampling the game's
        // image. A host may recycle a texture object for different content
        // (a texture streamer that reuses DEFAULT textures), and every material still
        // naming the old import would then show the new pixels -- normal maps
        // turning up as albedo. The copy is GPU to GPU on the shared queue: no
        // readback, no decode, and the game image is released as soon as the
        // token is.
        //
        // rtx.vramBudget: under device-local pressure a new copy keeps fewer top
        // mips. Shared imports above cost Remix nothing and are left alone.
        uint32_t pressureSkippedMips = 0;
        if (const uint32_t pressureCap = dxvk::vram_budget::importDimensionCap()) {
          while (firstMip + 1 < srcView->info().numLevels) {
            const VkExtent3D extent = srcImage->mipLevelExtent(srcView->info().minLevel + firstMip);
            if (std::max(extent.width, extent.height) <= pressureCap) {
              break;
            }
            ++firstMip;
            ++pressureSkippedMips;
          }
        }
        dxvk::DxvkImageCreateInfo copyInfo = {};
        copyInfo.type        = VK_IMAGE_TYPE_2D;
        copyInfo.format      = srcView->info().format;
        copyInfo.flags       = 0;
        copyInfo.sampleCount = VK_SAMPLE_COUNT_1_BIT;
        copyInfo.extent      = srcImage->mipLevelExtent(srcView->info().minLevel + firstMip);
        copyInfo.numLayers   = 1;
        copyInfo.mipLevels   = srcView->info().numLevels - firstMip;
        copyInfo.usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        copyInfo.stages      = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                             | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
        copyInfo.access      = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        copyInfo.tiling      = VK_IMAGE_TILING_OPTIMAL;
        copyInfo.layout      = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        auto dxvkDevice = remixDevice->GetDXVKDevice();
        auto copyImage = dxvkDevice->createImage(copyInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
          dxvk::DxvkMemoryStats::Category::RTXMaterialTexture, "Remix imported D3D11 texture");
        if (copyImage == nullptr) {
          return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        }
        dxvk::DxvkImageViewCreateInfo copyViewInfo = srcView->info();
        copyViewInfo.minLevel = 0;
        copyViewInfo.minLayer = 0;
        copyViewInfo.numLevels = copyInfo.mipLevels;
        auto copyView = dxvkDevice->createImageView(copyImage, copyViewInfo);
        s_hostImportStats.note(false, copyImage->memSize(),
          firstMip > 0 && srcImage->memSize() > copyImage->memSize() ? srcImage->memSize() - copyImage->memSize() : 0);
        if (pressureSkippedMips > 0) {
          // Each skipped top mip would have made the chain ~4x larger.
          dxvk::vram_budget::noteImportCapped(copyImage->memSize() * ((uint64_t(1) << (2 * std::min(pressureSkippedMips, 8u))) - 1));
        }

        auto readback = recordCopy ? dxvk::ApiRecorder::reserveTextureReadback() : dxvk::ApiRecorder::TextureReadback {};
        std::lock_guard lock { s_mutex };
        auto devLock = remixDevice->LockDevice();
        remixDevice->EmitCs([srcView, copyView, hash, hostEncoding, firstMip, replaceOnly, readback = std::move(readback),
                             flushHost = prepared->initFlushDeferred ? remixDevice : nullptr](dxvk::DxvkContext* ctx) {
          if (flushHost) {
            // Prepare deferred this: queue the game's initial upload ahead of the copy.
            flushHost->flushDeferredUploads();
          }
          const auto& src = srcView->image();
          const auto& dst = copyView->image();
          for (uint32_t mip = 0; mip < dst->info().mipLevels; ++mip) {
            const VkImageSubresourceLayers dstLayers = { VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1 };
            const VkImageSubresourceLayers srcLayers = {
              VK_IMAGE_ASPECT_COLOR_BIT, srcView->info().minLevel + firstMip + mip, srcView->info().minLayer, 1 };
            ctx->copyImage(dst, dstLayers, VkOffset3D { 0, 0, 0 },
                           src, srcLayers, VkOffset3D { 0, 0, 0 }, dst->mipLevelExtent(mip));
          }
          // copyImage recorded the transfer and its barriers on this context;
          // DXVK orders the copy before any later read of dst.
          registerImportedView(ctx, copyView, hash, hostEncoding, false, replaceOnly);
          dxvk::ApiRecorder::readbackTexture(ctx, dst, readback);
        });
        *out_handle = reinterpret_cast<remixapi_TextureHandle>(hash);
        fork_hooks::noteImportedTexture(*out_handle);
        return REMIXAPI_ERROR_CODE_SUCCESS;
      } catch (const std::exception& e) {
        dxvk::Logger::err(dxvk::str::format("ImportD3D11Texture: ", e.what()));
        return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
      }
    }

    void trackImportSource(const RemixApiImportSource& source, IUnknown* hostTexture) {
      vram_budget::registerImportToken(&source, hostTexture, source.view->image()->memSize());
    }

    void untrackImportSource(const RemixApiImportSource& source) {
      vram_budget::unregisterImportToken(&source);
    }

  } // namespace remix_api
} // namespace dxvk
