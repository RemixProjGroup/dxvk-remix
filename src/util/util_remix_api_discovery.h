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

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <mutex>

// The C header refuses to compile for 32-bit targets, but the bridge client only needs its types.
#if _WIN64 != 1
#define REMIX_ALLOW_X86
#endif
#include <remix/remix_c.h>
#if _WIN64 != 1
#undef REMIX_ALLOW_X86
#endif

// Struct discovery of the Remix API (remixapi_QueryStructSupport, remixapi_TakeIgnoredStructs), shared by the
// runtime, the bridge client and the unit tests. See docs/api-vnext-design.md, section 3.4.
namespace remixapi_discovery {

constexpr bool isKnownFunction(uint32_t function) {
  return function >= REMIXAPI_FUNCTION_CREATE_MATERIAL && function <= REMIXAPI_FUNCTION_DESCRIBE_INSTANCES;
}

// Returns the revision of sType that the runtime reads when it is chained on the function.
// Returns 0 when the runtime skips it.
// A struct added here must also be read by the function, and a struct the function stops reading must go.
constexpr uint32_t runtimeStructRevision(uint32_t function, remixapi_StructType sType) {
  switch (function) {
  case REMIXAPI_FUNCTION_CREATE_MATERIAL:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SPEC_GLOSS_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT:
    case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYERS_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYER_WEIGHTS_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_MESH:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MESH_INFO:
    case REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT:
    case REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT:
    case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_SETUP_CAMERA:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_CAMERA_INFO:
    case REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT:
    case REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_DRAW_INSTANCE:
  case REMIXAPI_FUNCTION_RETAINED_INSTANCE:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT:
    case REMIXAPI_STRUCT_TYPE_DEPRECATED_LEGACY_PARTICLE_SYSTEM:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_LIGHT:
  case REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_TEXTURE:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_TEXTURE_INFO:
    case REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO:
    case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS:
    return sType == REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO ? 1 : 0;
  case REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS:
    return sType == REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO ? 1 : 0;
  case REMIXAPI_FUNCTION_DESCRIBE_INSTANCES:
    // The instance's own extensions, and every remixapi_InstanceInfo extension that DrawInstance reads.
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO:
    case REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT:
      return 1;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO:
      return 0;
    default:
      return runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, sType);
    }
  default:
    return 0;
  }
}

// Returns true when the 32-bit bridge client forwards sType on the function to the server.
// It must match the pNext switches in bridge/src/client/remix_api.cpp.
// The bridge has no CreateMeshFromBuffers, UpdateMeshFromBuffers, SetSceneConventions or DescribeInstances, so it
// forwards nothing for those functions.
// UpdateLightDefinition forwards the same light structs as CreateLight.
constexpr bool bridgeForwardsStruct(uint32_t function, remixapi_StructType sType) {
  switch (function) {
  case REMIXAPI_FUNCTION_CREATE_MATERIAL:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT:
      return true;
    default:
      return false;
    }
  case REMIXAPI_FUNCTION_CREATE_MESH:
    return sType == REMIXAPI_STRUCT_TYPE_MESH_INFO;
  case REMIXAPI_FUNCTION_DRAW_INSTANCE:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT:
      return true;
    default:
      return false;
    }
  case REMIXAPI_FUNCTION_CREATE_LIGHT:
  case REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT:
      return true;
    default:
      return false;
    }
  case REMIXAPI_FUNCTION_CREATE_TEXTURE:
    return sType == REMIXAPI_STRUCT_TYPE_TEXTURE_INFO;
  default:
    return false;
  }
}

// Returns the revision that a client behind the bridge gets for sType on the function.
// The server runs the runtime of the same build, so a forwarded struct has the runtime's revision.
constexpr uint32_t bridgeStructRevision(uint32_t function, remixapi_StructType sType) {
  return bridgeForwardsStruct(function, sType) ? runtimeStructRevision(function, sType) : 0;
}

// The longest pNext chain that is walked. A longer chain is cut there, which also stops a cyclic chain.
constexpr uint32_t kMaxChainLength = 64;

// Calls onStruct(sType) for each struct chained from pNext, in order.
// Stops at a null pointer, at REMIXAPI_STRUCT_TYPE_NONE, or after kMaxChainLength structs.
template<typename Fn>
void forEachChained(const void* pNext, Fn&& onStruct) {
  struct Header {
    remixapi_StructType sType;
    void*               pNext;
  };
  const Header* pHeader = static_cast<const Header*>(pNext);
  for (uint32_t i = 0; pHeader != nullptr && i < kMaxChainLength; ++i) {
    if (pHeader->sType == REMIXAPI_STRUCT_TYPE_NONE) {
      break;
    }
    onStruct(pHeader->sType);
    pHeader = static_cast<const Header*>(pHeader->pNext);
  }
}

// The log behind remixapi_TakeIgnoredStructs. The lock is taken only when a struct is skipped.
class IgnoredStructLog {
public:
  static constexpr uint32_t kCapacity = 64;

  // Counts one skip of sType on the function. A new pair past kCapacity pairs is not kept.
  void note(uint32_t function, remixapi_StructType sType, bool droppedByBridge) {
    const uint32_t bridgeFlag = droppedByBridge ? 1u : 0u;
    std::lock_guard<std::mutex> lock { m_mutex };
    for (uint32_t i = 0; i < m_count; ++i) {
      remixapi_IgnoredStruct& entry = m_entries[i];
      if (entry.function == function && entry.sType == sType && entry.droppedByBridge == bridgeFlag) {
        if (entry.count != UINT32_MAX) {
          ++entry.count;
        }
        return;
      }
    }
    if (m_count < kCapacity) {
      m_entries[m_count++] = remixapi_IgnoredStruct { function, sType, 1u, bridgeFlag };
    }
  }

  // Counts every struct chained from pNext that the runtime skips on the function.
  void noteRuntimeChain(uint32_t function, const void* pNext) {
    forEachChained(pNext, [&](remixapi_StructType sType) {
      if (runtimeStructRevision(function, sType) == 0) {
        note(function, sType, false);
      }
    });
  }

  // Moves up to capacity entries to pOut and returns how many it moved.
  // With pOut null, returns the number of entries waiting and moves nothing.
  uint32_t take(remixapi_IgnoredStruct* pOut, uint32_t capacity) {
    std::lock_guard<std::mutex> lock { m_mutex };
    if (pOut == nullptr) {
      return m_count;
    }
    const uint32_t taken = capacity < m_count ? capacity : m_count;
    for (uint32_t i = 0; i < taken; ++i) {
      pOut[i] = m_entries[i];
    }
    for (uint32_t i = taken; i < m_count; ++i) {
      m_entries[i - taken] = m_entries[i];
    }
    m_count -= taken;
    return taken;
  }

private:
  std::mutex m_mutex;
  std::array<remixapi_IgnoredStruct, kCapacity> m_entries {};
  uint32_t m_count = 0;
};

}
